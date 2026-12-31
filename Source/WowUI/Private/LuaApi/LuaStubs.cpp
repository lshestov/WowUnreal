#include "LuaApiRegistry.h"
#include "LuaHelpApi.h"
#include "LuaTicketApi.h"
#include "WowEntityManager.h"
#include "WowEntity.h"
#include "WowConnectionManager.h"
#include "WowPacketHandler.h"
#include "WowPetActionUi.h"
#include "WowUpdateFields.h"
#include "WowAnimationController.h"
#include "WowEventSystem.h"
#include "WowChatColors.h"
#include "WowChatLanguage.h"
#include "WowQuestDialogText.h"
#include "Coord/WowCoordinate.h"
#include "Formats/Dbc/DbcStore.h"
#include "Formats/Dbc/SpellDbc.h"
#include "Formats/Dbc/SpellIconDbc.h"
#include "Formats/Dbc/TalentTabDbc.h"
#include "WowAddonLoader.h"
#include "Mpq/MpqManager.h"
#include "WowLuaVM.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "UnrealClient.h"
#include "Framework/Application/SlateApplication.h"
#include "Misc/App.h"
// WowAudioManager is in WowWorld module — not directly accessible from WowUI
#include "WowFrameManager.h"
#include "Components/Image.h"
#include "Engine/Texture2D.h"

#if __has_include("lua.h")
extern "C" {
#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
}

DEFINE_LOG_CATEGORY_STATIC(LogWowLuaStub, Verbose, All);

// WoW 3.3.5a Combat Rating Types (from PlayerFields.h / azerothcore)
namespace WowCombatRating
{
    inline constexpr int32 WEAPON_SKILL = 0;
    inline constexpr int32 DEFENCE = 1;
    inline constexpr int32 DODGE = 2;
    inline constexpr int32 PARRY = 3;
    inline constexpr int32 BLOCK = 4;
    inline constexpr int32 HIT_MELEE = 5;
    inline constexpr int32 HIT_RANGED = 6;
    inline constexpr int32 HIT_SPELL = 7;
    inline constexpr int32 CRIT_MELEE = 8;
    inline constexpr int32 CRIT_RANGED = 9;
    inline constexpr int32 CRIT_SPELL = 10;
    inline constexpr int32 HIT_TAKEN_MELEE = 11;
    inline constexpr int32 HIT_TAKEN_RANGED = 12;
    inline constexpr int32 HIT_TAKEN_SPELL = 13;
    inline constexpr int32 CRIT_TAKEN_MELEE = 14;
    inline constexpr int32 CRIT_TAKEN_RANGED = 15;
    inline constexpr int32 CRIT_TAKEN_SPELL = 16;
    inline constexpr int32 HASTE_MELEE = 17;
    inline constexpr int32 HASTE_RANGED = 18;
    inline constexpr int32 HASTE_SPELL = 19;
    inline constexpr int32 HIT_TAKEN = 20;
    inline constexpr int32 CRIT_TAKEN = 21;
    inline constexpr int32 RESILIENCE = 22;
    inline constexpr int32 HASTE = 23;
    inline constexpr int32 EXPERTISE = 24;
}

// WoW 3.3.5a Unit Flags
namespace WowUnitFlags
{
    inline constexpr uint32 IN_COMBAT = 0x00080000;
}

// WoW 3.3.5a School mask for spells (for GetSpellCritChance)
namespace WowSpellSchool
{
    inline constexpr int32 PHYSICAL = 0;
    inline constexpr int32 HOLY = 1;
    inline constexpr int32 FIRE = 2;
    inline constexpr int32 NATURE = 3;
    inline constexpr int32 FROST = 4;
    inline constexpr int32 SHADOW = 5;
    inline constexpr int32 ARCANE = 6;
}

// Macro for simple stubs that return a fixed value
#define STUB_RETURN_NIL(name) \
    static int L_##name(lua_State* L) { lua_pushnil(L); return 1; }
#define STUB_RETURN_ZERO(name) \
    static int L_##name(lua_State* L) { lua_pushnumber(L, 0); return 1; }
#define STUB_RETURN_FALSE(name) \
    static int L_##name(lua_State* L) { lua_pushboolean(L, 0); return 1; }
#define STUB_RETURN_TRUE(name) \
    static int L_##name(lua_State* L) { lua_pushboolean(L, 1); return 1; }
#define STUB_RETURN_EMPTY(name) \
    static int L_##name(lua_State* L) { lua_pushstring(L, ""); return 1; }
#define STUB_RETURN_NONE(name) \
    static int L_##name(lua_State* L) { return 0; }

// Helper: resolve common WoW unit strings to entity GUID
static uint64 ResolveGuidByName(const FWowLuaContext* Ctx, const FString& Name)
{
    if (!Ctx || !Ctx->EntityManager || !Ctx->ConnectionManager || Name.IsEmpty())
    {
        return 0;
    }

    const FString CharacterName = Ctx->ConnectionManager->GetCharacterName();
    if (!CharacterName.IsEmpty() && CharacterName.Equals(Name, ESearchCase::IgnoreCase))
    {
        return Ctx->EntityManager->LocalPlayerGuid;
    }

    for (const TPair<uint64, FString>& Pair : Ctx->ConnectionManager->PacketHandler.PlayerNameCache)
    {
        if (Pair.Value.Equals(Name, ESearchCase::IgnoreCase))
        {
            return Pair.Key;
        }
    }

    const FWowGroupInfo& GroupInfo = Ctx->ConnectionManager->PacketHandler.GroupInfo;
    for (const FWowGroupMember& Member : GroupInfo.Members)
    {
        if (Member.Guid != 0 && Member.Name.Equals(Name, ESearchCase::IgnoreCase))
        {
            return Member.Guid;
        }
    }

    for (const TPair<uint64, TSharedPtr<FWowEntity>>& Pair : Ctx->EntityManager->GetAll())
    {
        const TSharedPtr<FWowEntity>& EntityPtr = Pair.Value;
        if (!EntityPtr.IsValid() || !EntityPtr->IsUnit() || EntityPtr->IsPlayer())
        {
            continue;
        }

        if (const FString* CreatureName = Ctx->ConnectionManager->PacketHandler.CreatureNameCache.Find(EntityPtr->Entry))
        {
            if (CreatureName->Equals(Name, ESearchCase::IgnoreCase))
            {
                return Pair.Key;
            }
        }
    }

    return 0;
}

static uint64 ResolveDirectUnitGuid(const FWowLuaContext* Ctx, const FString& UnitToken, bool bAllowNameFallback)
{
    if (!Ctx || !Ctx->EntityManager)
    {
        return 0;
    }

    if (UnitToken.Equals(TEXT("player"), ESearchCase::IgnoreCase))
    {
        return Ctx->EntityManager->LocalPlayerGuid;
    }

    if (UnitToken.Equals(TEXT("target"), ESearchCase::IgnoreCase) && Ctx->ConnectionManager)
    {
        return static_cast<uint64>(Ctx->ConnectionManager->GetTargetGuid());
    }
    if(UnitToken.Equals(TEXT("npc"),ESearchCase::IgnoreCase) && Ctx->ConnectionManager)
    {
        const auto& Handler=Ctx->ConnectionManager->PacketHandler;
        if (Handler.Petition.Registrar.Guid) return Handler.Petition.Registrar.Guid;
        if (Handler.TaxiData.bTaxiWindowOpen) return Handler.TaxiData.NpcGuid;
        if (Handler.Auction.Guid) return Handler.Auction.Guid;
        if (Handler.Tabard.Open) return Handler.Tabard.Vendor;
        if (Handler.CurrentTrade.bTradeOpen) return Handler.CurrentTrade.TraderGuid;
        if (Handler.Merchant.Open) return Handler.Merchant.Guid;
        if (Handler.CurrentBankerGuid) return Handler.CurrentBankerGuid;
        // A trainer list replaces the NPC's gossip, or opens without gossip at all.
        if (Handler.Trainer.Guid && Handler.Trainer.Guid != Ctx->EntityManager->LocalPlayerGuid)
            return Handler.Trainer.Guid;
        return Handler.GossipMenu.Guid;
    }

    if (UnitToken.Equals(TEXT("focus"), ESearchCase::IgnoreCase))
    {
        return Ctx->FocusGuid && (Ctx->ConnectionManager?Ctx->ConnectionManager->PacketHandler.FindUiUnit(Ctx->FocusGuid):Ctx->EntityManager->Find(Ctx->FocusGuid))?Ctx->FocusGuid:0;
    }

    if(UnitToken.StartsWith(TEXT("arena"),ESearchCase::IgnoreCase))
    {
        const bool Pet=UnitToken.StartsWith(TEXT("arenapet"),ESearchCase::IgnoreCase); const FString Index=UnitToken.RightChop(Pet?8:5);
        if(Index.Len()!=1 || Index[0]<TCHAR('1') || Index[0]>TCHAR('5') || !Ctx->ArenaOpponents.IsValidIndex(Index[0]-TCHAR('1'))) return 0;
        const uint64 Guid=Ctx->ArenaOpponents[Index[0]-TCHAR('1')]; if(!Pet) return Guid;
        const auto* Owner=Ctx->ConnectionManager?Ctx->ConnectionManager->PacketHandler.FindUiUnit(Guid):Ctx->EntityManager->Find(Guid);
        return WowLuaApi::ArenaPetGuid(Owner);
    }

    if (UnitToken.Equals(TEXT("mouseover"), ESearchCase::IgnoreCase))
    {
        return Ctx->EntityManager->FindUnit(Ctx->WorldMouseoverGuid) ? Ctx->WorldMouseoverGuid : 0;
    }

    if (UnitToken.Equals(TEXT("vehicle"), ESearchCase::IgnoreCase) && Ctx->ConnectionManager)
    {
        const auto* Vehicle = Ctx->ConnectionManager->PacketHandler.GetRiddenVehicle(Ctx->EntityManager->GetLocalPlayer());
        return Vehicle ? Vehicle->Guid : 0;
    }
    if (UnitToken.StartsWith(TEXT("partypet"), ESearchCase::IgnoreCase))
    {
        if (!Ctx->ConnectionManager)
        {
            return 0;
        }

        const FString IndexString = UnitToken.RightChop(8);
        if (IndexString.Len() != 1 || IndexString[0] < TCHAR('1') || IndexString[0] > TCHAR('4'))
        {
            return 0;
        }

        const int32 PartyIndex = IndexString[0] - TCHAR('1');
        const FWowGroupInfo& GroupInfo = Ctx->ConnectionManager->PacketHandler.GroupInfo;
        const auto* PartyEntry=GroupInfo.PartyMember(PartyIndex);
        if (!PartyEntry)
        {
            return 0;
        }

        return WowLuaApi::ResolveGroupPetGuid(Ctx->ConnectionManager->PacketHandler, PartyEntry->Guid);
    }

    if (UnitToken.StartsWith(TEXT("party"), ESearchCase::IgnoreCase))
    {
        if (!Ctx->ConnectionManager)
        {
            return 0;
        }

        const FString IndexString = UnitToken.RightChop(5);
        if (IndexString.Len() != 1 || IndexString[0] < TCHAR('1') || IndexString[0] > TCHAR('4'))
        {
            return 0;
        }

        const int32 PartyIndex = IndexString[0] - TCHAR('1');
        const FWowGroupInfo& GroupInfo = Ctx->ConnectionManager->PacketHandler.GroupInfo;
        const auto* Member=GroupInfo.PartyMember(PartyIndex); return Member?Member->Guid:0;
    }

    if (UnitToken.StartsWith(TEXT("raidpet"), ESearchCase::IgnoreCase) && Ctx->ConnectionManager)
    {
        const FString IndexString=UnitToken.RightChop(7);
        if(IndexString.IsEmpty() || !IndexString.IsNumeric()) return 0;
        const int32 Index=FCString::Atoi(*IndexString); auto& H=Ctx->ConnectionManager->PacketHandler;
        if(!H.GroupInfo.IsRaidGroup() || Index<1 || Index>H.GroupInfo.MemberCount) return 0;
        const uint64 Owner=Index==1?Ctx->EntityManager->LocalPlayerGuid:H.GroupInfo.Members[Index-2].Guid;
        return WowLuaApi::ResolveGroupPetGuid(H,Owner);
    }
    if (UnitToken.StartsWith(TEXT("raid"), ESearchCase::IgnoreCase))
    {
        if (!Ctx->ConnectionManager)
        {
            return 0;
        }

        const FString IndexString = UnitToken.RightChop(4);
        if (IndexString.IsEmpty())
        {
            return 0;
        }

        for (const TCHAR Digit : IndexString)
        {
            if (!FChar::IsDigit(Digit))
            {
                return 0;
            }
        }

        const FWowGroupInfo& GroupInfo = Ctx->ConnectionManager->PacketHandler.GroupInfo;
        if (!GroupInfo.IsRaidGroup())
        {
            return 0;
        }

        const int32 RaidIndex = FCString::Atoi(*IndexString);
        if (RaidIndex <= 0)
        {
            return 0;
        }

        if (RaidIndex == 1)
        {
            return Ctx->EntityManager->LocalPlayerGuid;
        }

        const int32 MemberIndex = RaidIndex - 2;
        return GroupInfo.Members.IsValidIndex(MemberIndex) ? GroupInfo.Members[MemberIndex].Guid : 0;
    }

    if(bAllowNameFallback && Ctx->ConnectionManager)
    {
        auto& H=Ctx->ConnectionManager->PacketHandler;
        for(const auto& Pair:H.PlayerNameCache)
            if(Pair.Value.Equals(UnitToken,ESearchCase::IgnoreCase) && H.FindUiUnit(Pair.Key)) return Pair.Key;
    }
    return 0;
}

static uint64 ResolveQuestNpcGuid(const FWowLuaContext* Context)
{
    if (!Context || !Context->ConnectionManager || !Context->EntityManager) return 0;
    const auto& Handler = Context->ConnectionManager->PacketHandler;
    if (Context->bQuestDialogActive && Handler.QuestDetails.QuestId)
    {
        const auto& Quest = Handler.QuestDetails;
        // A different pending share can leave a divider on an ordinary NPC offer.
        const uint64 Sharer = Quest.GetSharingPlayer(Handler.EntityManager.LocalPlayerGuid);
        return Sharer ? Sharer : Quest.QuestGiverGuid;
    }
    const auto& Menu = Handler.GossipMenu;
    return Menu.bQuestList && Menu.Revision && Menu.Revision == Context->ShownQuestMenuRevision ? Menu.Guid : 0;
}

static uint64 ResolveUnitGuidToken(const FWowLuaContext* Ctx, const FString& UnitToken, bool bAllowNameFallback = true)
{
    if (!Ctx || UnitToken.IsEmpty())
    {
        return 0;
    }

    if (UnitToken.Equals(TEXT("pet"), ESearchCase::IgnoreCase))
    {
        const uint64 Guid = Ctx->EntityManager ? Ctx->EntityManager->GetLocalPetGuid() : 0;
        // The entity can disappear before the server clears the owner's GUID.
        return Guid && Ctx->EntityManager->FindUnit(Guid) ? Guid : 0;
    }

    if (UnitToken.Equals(TEXT("questnpc"), ESearchCase::IgnoreCase))
    {
        const uint64 Guid = ResolveQuestNpcGuid(Ctx);
        const auto* Unit = Guid && Ctx->ConnectionManager ? Ctx->ConnectionManager->PacketHandler.FindUiUnit(Guid) : nullptr;
        return Unit && Unit->IsUnit() ? Guid : 0;
    }

    if (const uint64 DirectGuid = ResolveDirectUnitGuid(Ctx, UnitToken, bAllowNameFallback))
    {
        return DirectGuid;
    }

    if (UnitToken.EndsWith(TEXT("target"), ESearchCase::IgnoreCase) && UnitToken.Len() > 6)
    {
        const FString BaseToken = UnitToken.LeftChop(6);
        const uint64 BaseGuid = ResolveUnitGuidToken(Ctx, BaseToken, bAllowNameFallback);
        if (BaseGuid == 0)
        {
            return 0;
        }

        if (BaseToken.Equals(TEXT("player"), ESearchCase::IgnoreCase) && Ctx->ConnectionManager)
        {
            const uint64 CurrentTargetGuid = static_cast<uint64>(Ctx->ConnectionManager->GetTargetGuid());
            if (CurrentTargetGuid != 0)
            {
                return CurrentTargetGuid;
            }
        }

        if (FWowEntity* BaseEntity = Ctx->ConnectionManager?Ctx->ConnectionManager->PacketHandler.FindUiUnit(BaseGuid):Ctx->EntityManager->Find(BaseGuid))
        {
            return BaseEntity->GetField64(UnitField::TARGET);
        }

        return 0;
    }

    return bAllowNameFallback ? ResolveGuidByName(Ctx, UnitToken) : 0;
}

static uint64 ResolveUnitGuid(lua_State* L, int ArgIdx = 1)
{
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    if (!Ctx || !Ctx->EntityManager) return 0;

    const FString UnitToken = UTF8_TO_TCHAR(luaL_optstring(L, ArgIdx, "player"));
    return ResolveUnitGuidToken(Ctx, UnitToken);
}

// Helper: resolve unit string to entity (wraps ResolveUnitGuid for backwards compatibility)
static FWowEntity* ResolveUnit(lua_State* L, int ArgIdx = 1)
{
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    if (!Ctx || !Ctx->EntityManager) return nullptr;

    uint64 Guid = ResolveUnitGuid(L, ArgIdx);
    return Guid?(Ctx->ConnectionManager?Ctx->ConnectionManager->PacketHandler.FindUiUnit(Guid):Ctx->EntityManager->Find(Guid)):nullptr;
}

enum class EWowUnitRelationship : uint8
{
    Hostile,
    Neutral,
    Friendly,
};

static uint64 ResolveControllingGuid(const FWowEntity* Entity)
{
    if (!Entity)
    {
        return 0;
    }

    if (!Entity->IsUnit())
    {
        return Entity->Guid;
    }

    const FWowUnitEntity* Unit = static_cast<const FWowUnitEntity*>(Entity);
    const uint64 CharmedByGuid = Unit->GetField64(UnitField::CHARMEDBY);
    if (CharmedByGuid != 0)
    {
        return CharmedByGuid;
    }

    const uint64 SummonedByGuid = Unit->GetField64(UnitField::SUMMONEDBY);
    if (SummonedByGuid != 0)
    {
        return SummonedByGuid;
    }

    const uint64 CreatedByGuid = Unit->GetField64(UnitField::CREATEDBY);
    if (CreatedByGuid != 0)
    {
        return CreatedByGuid;
    }

    return Entity->Guid;
}

static bool IsGuidInPlayerGroup(const FWowLuaContext* Ctx, uint64 Guid)
{
    if (!Ctx || !Ctx->EntityManager || Guid == 0)
    {
        return false;
    }

    if (Guid == Ctx->EntityManager->LocalPlayerGuid)
    {
        return true;
    }

    if (!Ctx->ConnectionManager)
    {
        return false;
    }

    const FWowGroupInfo& GroupInfo = Ctx->ConnectionManager->PacketHandler.GroupInfo;
    return GroupInfo.FindMember(Guid) != nullptr;
}

static EWowUnitRelationship GetUnitRelationship(const FWowLuaContext* Ctx, const FWowEntity* Unit1, const FWowEntity* Unit2)
{
    const int32 Rank=WowLuaApi::UnitReactionRank(Ctx,Unit1,Unit2);
    return Rank>=5?EWowUnitRelationship::Friendly:Rank<4?EWowUnitRelationship::Hostile:EWowUnitRelationship::Neutral;
}

template <uint32 PlayerFlag, uint16 GroupFlag>
static int L_UnitPresenceFlag(lua_State* L)
{
    luaL_checkstring(L, 1);
    const auto* Context = WowLuaApi::GetContext(L);
    const uint64 Guid = ResolveUnitGuid(L);
    const auto* Entities = Context ? Context->EntityManager : nullptr;
    const auto* Unit = Guid && Entities ? Entities->Find(Guid) : nullptr;
    bool bSet = false;
    if (Unit && Unit->IsPlayer())
    {
        const auto* Player = static_cast<const FWowPlayerEntity*>(Unit);
        bSet = (Player->GetPlayerFlags() & PlayerFlag) != 0;
        if constexpr (PlayerFlag == WowPlayerFlags::AFK)
        {
            const auto* Local = Entities->GetLocalPlayer();
            bSet = bSet && Local && !WowLuaApi::CanUnitAttack(Context, Local, Player);
        }
    }
    else if (!Unit && Guid && Context && Context->ConnectionManager)
    {
        const auto& Handler = Context->ConnectionManager->PacketHandler;
        if (Handler.GroupInfo.FindMember(Guid))
        {
            if (const auto* Member = Handler.RemoteGroupMembers.Find(Guid))
                bSet = (Member->Status & GroupFlag) != 0;
        }
    }

    if (bSet) lua_pushnumber(L, 1.0); else lua_pushnil(L);
    return 1;
}

static int L_UnitPlayerOrPetInGroup(lua_State* L,bool Raid)
{
    const auto* C=WowLuaApi::GetContext(L); const uint64 Guid=ResolveUnitGuid(L);
    bool Found=false;
    if(C && C->ConnectionManager && C->EntityManager && Guid)
    {
        const auto& Group=C->ConnectionManager->PacketHandler.GroupInfo;
        if(!Group.IsEmpty() && (!Raid || Group.IsRaidGroup()))
        {
            const auto Matches=[&](uint64 Member)
            {
                if(Guid==Member) return true;
                const auto* E=C->ConnectionManager->PacketHandler.FindUiUnit(Member); if(!E) return false;
                const uint64 Pet=E->GetField64(UnitField::CHARM)?E->GetField64(UnitField::CHARM):E->GetField64(UnitField::SUMMON);
                return Pet && Pet==Guid;
            };
            if(Raid) Found=Matches(C->EntityManager->LocalPlayerGuid);
            for(const auto& Member:Group.Members) if((Raid || Member.Group==Group.SelfSubgroup) && Matches(Member.Guid)) {Found=true; break;}
        }
    }
    if(Found) lua_pushinteger(L,1); else lua_pushnil(L); return 1;
}

uint32 WowLuaApi::CombatLogFlags(FWowLuaContext* C,uint64 Guid)
{
    if(!Guid) return 0x80000000u;
    const auto* Entity=C && C->EntityManager?C->EntityManager->Find(Guid):nullptr;
    const uint64 Owner=Entity?ResolveControllingGuid(Entity):Guid;
    const bool Mine=C && C->EntityManager && Owner==C->EntityManager->LocalPlayerGuid;
    const bool Group=C && C->ConnectionManager && C->ConnectionManager->PacketHandler.GroupInfo.FindMember(Owner);
    const bool Player=(Entity && Entity->IsPlayer()) || (Guid>>48)==0;
    const bool Pet=(Guid>>48)==0xf140;
    const bool Controlled=(Owner>>48)==0 || (Pet && Owner==Guid);
    const auto Relation=Mine || Group?EWowUnitRelationship::Friendly:GetUnitRelationship(C,C && C->EntityManager?C->EntityManager->GetLocalPlayer():nullptr,Entity);
    uint32 Flags=Mine?1:Group?(C->ConnectionManager->PacketHandler.GroupInfo.IsRaidGroup()?4:2):8;
    Flags|=Relation==EWowUnitRelationship::Friendly?0x10:Relation==EWowUnitRelationship::Hostile?0x40:0x20;
    Flags|=Controlled?0x100:0x200;
    Flags|=Player?0x400:Pet?0x1000:Entity && Entity->IsGameObject()?0x4000:0x800;
    if(C && C->ConnectionManager && C->ConnectionManager->GetTargetGuid()==Guid) Flags|=0x10000;
    return Flags;
}

// ─── Instance / Group ───────────────────────────────────────────────────────────
static int L_IsInInstance(lua_State* L)
{
    const auto* C=WowLuaApi::GetContext(L);
    const auto* Map=C && C->ConnectionManager?FDbcStore::Get().Maps().GetById(C->ConnectionManager->PacketHandler.CurrentMapId):nullptr;
    const char* Types[]={"none","party","raid","pvp","arena"};
    const uint32 Type=Map && Map->MapType<UE_ARRAY_COUNT(Types)?Map->MapType:0;
    lua_pushboolean(L,Type!=0); lua_pushstring(L,Types[Type]);
    return 2;
}
static int L_GetInstanceInfo(lua_State* L)
{
    const auto* C=WowLuaApi::GetContext(L); const auto* H=C && C->ConnectionManager?&C->ConnectionManager->PacketHandler:nullptr;
    const auto* Map=H?FDbcStore::Get().Maps().GetById(H->CurrentMapId):nullptr;
    const char* Types[]={"none","party","raid","pvp","arena"};
    const uint32 Type=Map && Map->MapType<UE_ARRAY_COUNT(Types)?Map->MapType:0;
    if(Map) lua_pushstring(L,TCHAR_TO_UTF8(*Map->Name)); else lua_pushnil(L);
    lua_pushstring(L,Types[Type]);
    const uint32 Difficulty=Map ? H->InstanceDifficulty+1 : 0;
    lua_pushinteger(L,Difficulty);
    const auto* Detail = Map ? FDbcStore::Get().Maps().GetDifficulty(Map->ID,H->InstanceDifficulty) : nullptr;
    if (Detail && !Detail->Label.IsEmpty())
    {
        lua_getglobal(L,TCHAR_TO_UTF8(*Detail->Label));
        if (!lua_isstring(L,-1)) { lua_pop(L,1); lua_pushstring(L,""); }
    }
    else lua_pushstring(L,"");
    const uint32 Max=Detail ? Detail->MaxPlayers : 0;
    lua_pushinteger(L,Max); lua_pushinteger(L,Map ? H->DynamicDifficulty : 0);
    if (Map) lua_pushboolean(L,(Map->Flags & 0x100)!=0); else lua_pushnil(L);
    return 7;
}

static int L_GetNumPartyMembers(lua_State* L)
{
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    if (Ctx && Ctx->ConnectionManager)
    {
        const FWowGroupInfo& GroupInfo = Ctx->ConnectionManager->PacketHandler.GroupInfo;
        if (!GroupInfo.IsEmpty())
        {
            lua_pushnumber(L, GroupInfo.PartyCount());
            return 1;
        }
    }

    lua_pushnumber(L, 0);
    return 1;
}

static int L_GetNumRaidMembers(lua_State* L)
{
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    if (Ctx && Ctx->ConnectionManager)
    {
        const FWowGroupInfo& GroupInfo = Ctx->ConnectionManager->PacketHandler.GroupInfo;
        if (!GroupInfo.IsEmpty() && GroupInfo.IsRaidGroup())
        {
            lua_pushnumber(L, GroupInfo.MemberCount);
            return 1;
        }
    }

    lua_pushnumber(L, 0);
    return 1;
}

static int L_IsInGuild(lua_State* L)
{
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    if (Ctx && Ctx->ConnectionManager)
    {
        const FString& GuildName = Ctx->ConnectionManager->PacketHandler.GuildName;
        lua_pushboolean(L, !GuildName.IsEmpty() ? 1 : 0);
        return 1;
    }

    lua_pushboolean(L, 0);
    return 1;
}
static int L_GetMoney(lua_State* L)
{
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    if (Ctx && Ctx->EntityManager)
    {
        FWowPlayerEntity* Player = Ctx->EntityManager->GetLocalPlayer();
        if (Player)
        {
            lua_pushnumber(L, Player->GetCoinage());
            return 1;
        }
    }
    lua_pushnumber(L, 0);
    return 1;
}
static int L_InCombatLockdown(lua_State* L)
{
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    if (Ctx && Ctx->EntityManager)
    {
        FWowPlayerEntity* Player = Ctx->EntityManager->GetLocalPlayer();
        if (Player)
        {
            uint32 UnitFlags = Player->GetUnitFlags();
            // Check UNIT_FLAG_IN_COMBAT (0x00080000)
            bool InCombat = (UnitFlags & 0x80000) != 0;
            lua_pushboolean(L, InCombat ? 1 : 0);
            return 1;
        }
    }
    lua_pushboolean(L, 0);
    return 1;
}

static int L_IsResting(lua_State* L)
{
    const auto* Context = WowLuaApi::GetContext(L);
    const auto* Player = Context && Context->EntityManager ? Context->EntityManager->GetLocalPlayer() : nullptr;
    if (Player && (Player->GetPlayerFlags() & WowPlayerFlags::RESTING)) lua_pushnumber(L, 1.0);
    else lua_pushnil(L);
    return 1;
}

static int L_IsMounted(lua_State* L)
{
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    if (Ctx && Ctx->EntityManager)
    {
        FWowPlayerEntity* Player = Ctx->EntityManager->GetLocalPlayer();
        if (Player)
        {
            uint32 MountDisplayId = Player->GetMountDisplayId();
            lua_pushboolean(L, MountDisplayId > 0 ? 1 : 0);
            return 1;
        }
    }
    lua_pushboolean(L, 0);
    return 1;
}

static int L_IsFlying(lua_State* L)
{
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    if (Ctx && Ctx->EntityManager)
    {
        FWowPlayerEntity* Player = Ctx->EntityManager->GetLocalPlayer();
        if (Player)
        {
            uint32 MoveFlags = Player->Movement.MoveFlags;
            // Build 12340: 0x00800000 is DESCENDING, not FLYING.
            bool IsFlying = (MoveFlags & 0x02000000) != 0;
            lua_pushboolean(L, IsFlying ? 1 : 0);
            return 1;
        }
    }
    lua_pushboolean(L, 0);
    return 1;
}

static int L_IsSwimming(lua_State* L)
{
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    const auto* Player = Ctx && Ctx->EntityManager ? Ctx->EntityManager->GetLocalPlayer() : nullptr;
    bool bSwimming = Player && (Player->Movement.MoveFlags & WowMovementFlags::SWIMMING);
    if (Player && Ctx->ResolveActor && !Player->Movement.bHasActiveSpline)
    {
        const auto* Character = Cast<ACharacter>(Ctx->ResolveActor(Player->Guid));
        if (const auto* Movement = Character ? Character->GetCharacterMovement() : nullptr)
            bSwimming = Movement->IsSwimming();
    }
    if (bSwimming) lua_pushnumber(L, 1.0);
    else lua_pushnil(L);
    return 1;
}

static int L_GetUnitSpeed(lua_State* L)
{
    luaL_checkstring(L, 1);
    const auto* Unit = ResolveUnit(L);
    double Speed = 0.0;
    if (Unit && Unit->IsUnit())
    {
        const auto& Move = Unit->Movement;
        const auto* Ctx = WowLuaApi::GetContext(L);
        const auto* Character = Unit->Guid == Ctx->EntityManager->LocalPlayerGuid && Ctx->ResolveActor ?
            Cast<ACharacter>(Ctx->ResolveActor(Unit->Guid)) : nullptr;
        if (Move.bHasActiveSpline)
            Speed = Move.GetSplineSpeed();
        else if (const auto* Movement = Character ? Character->GetCharacterMovement() : nullptr)
            Speed = (Movement->IsSwimming() || Movement->IsFlying() ? Movement->Velocity.Size() : Movement->Velocity.Size2D()) / FWowCoordinate::SCALE;
        else
        {
            const uint32 Flags = Move.MoveFlags;
            const bool bBackwards = (Flags & WowMovementFlags::BACKWARD) != 0;
            if (Flags & (WowMovementFlags::FORWARD | WowMovementFlags::BACKWARD | WowMovementFlags::STRAFE_LEFT |
                WowMovementFlags::STRAFE_RIGHT | WowMovementFlags::ASCENDING | WowMovementFlags::DESCENDING))
            {
                if (Flags & WowMovementFlags::SWIMMING) Speed = bBackwards ? Move.SwimBackSpeed : Move.SwimSpeed;
                else if (Flags & WowMovementFlags::FLYING) Speed = bBackwards ? Move.FlightBackSpeed : Move.FlightSpeed;
                else if (Flags & WowMovementFlags::WALK_MODE) Speed = Move.WalkSpeed;
                else Speed = bBackwards ? Move.RunBackSpeed : Move.RunSpeed;
            }
        }
    }
    lua_pushnumber(L, Speed);
    return 1;
}

static int L_IsFalling(lua_State* L)
{
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    if (Ctx && Ctx->EntityManager)
    {
        FWowPlayerEntity* Player = Ctx->EntityManager->GetLocalPlayer();
        if (Player)
        {
            uint32 MoveFlags = Player->Movement.MoveFlags;
            // Build 12340: 0x00000002 is BACKWARD, not FALLING.
            bool IsFalling = (MoveFlags & 0x00001000) != 0;
            lua_pushboolean(L, IsFalling ? 1 : 0);
            return 1;
        }
    }
    lua_pushboolean(L, 0);
    return 1;
}

static int L_IsStealthed(lua_State* L)
{
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    if (Ctx && Ctx->EntityManager)
    {
        FWowPlayerEntity* Player = Ctx->EntityManager->GetLocalPlayer();
        if (Player)
        {
            const double Now = FPlatformTime::Seconds();
            for (const FAuraInfo& Aura : Player->Auras)
            {
                if (!Aura.bActive || (Aura.DurationMs && Aura.UpdatedAt + Aura.RemainingMs / 1000.0 <= Now)) continue;
                const auto* Spell = FDbcStore::Get().Spells().GetById(Aura.SpellId);
                if (!Spell) continue;
                // SPELL_AURA_MOD_STEALTH covers every Stealth/Prowl rank and
                // other genuine stealth effects; invisibility is a separate aura.
                for (uint32 Type : Spell->EffectApplyAuraName) if (Type == 16)
                {
                    lua_pushboolean(L, 1);
                    return 1;
                }
            }
        }
    }
    lua_pushboolean(L, 0);
    return 1;
}

// GetPlayerMapPosition("player") → x, y (map coordinates 0.0-1.0)
static int L_GetPlayerMapPosition(lua_State* L)
{
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    const char* Unit = luaL_optstring(L, 1, "player");

    if (Ctx && Ctx->EntityManager)
    {
        FWowEntity* Entity = ResolveUnit(L);
        if (Entity)
        {
            // Get world position from movement info
            const FVector& Position = Entity->Movement.Position;

            // TODO: Convert world coordinates to proper map coordinates (0.0-1.0)
            // For now, normalize assuming a standard map size
            // WoW maps are typically ~34000x34000 world units
            float MapX = (Position.X + 17066.0f) / 34132.0f;
            float MapY = (Position.Y + 17066.0f) / 34132.0f;

            // Clamp to valid range
            MapX = FMath::Clamp(MapX, 0.0f, 1.0f);
            MapY = FMath::Clamp(MapY, 0.0f, 1.0f);

            lua_pushnumber(L, MapX);
            lua_pushnumber(L, MapY);
            return 2;
        }
    }

    lua_pushnumber(L, 0);
    lua_pushnumber(L, 0);
    return 2;
}

// ─── Unit API ─────────────────────────────────────────────────────────────────
static int PushUnitName(lua_State* L, const char* unit, bool bQuestNpc)
{
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);

    if (strcmp(unit, "player") == 0 && Ctx && Ctx->ConnectionManager)
    {
        FString CharName = Ctx->ConnectionManager->GetCharacterName();
        if (!CharName.IsEmpty())
        {
            lua_pushstring(L, TCHAR_TO_UTF8(*CharName));
            return 1;
        }
    }

    const uint64 Guid = bQuestNpc ? ResolveQuestNpcGuid(Ctx) : ResolveUnitGuid(L);
    if (Guid != 0 && Ctx && Ctx->ConnectionManager)
    {
        // Check player name cache first
        if (const FString* PlayerName = Ctx->ConnectionManager->PacketHandler.PlayerNameCache.Find(Guid))
        {
            lua_pushstring(L, TCHAR_TO_UTF8(**PlayerName));
            return 1;
        }

        if (const auto* Name = Ctx->ConnectionManager->PacketHandler.FindLocalPetName(Guid))
        {
            lua_pushstring(L, TCHAR_TO_UTF8(**Name));
            return 1;
        }
        for(const auto& Pair:Ctx->ConnectionManager->PacketHandler.RemoteGroupMembers)
            if(Pair.Value.Pet.Guid==Guid && !Pair.Value.PetName.IsEmpty()) {lua_pushstring(L,TCHAR_TO_UTF8(*Pair.Value.PetName)); return 1;}
        // For NPCs, look up by entry ID in creature name cache
        FWowEntity* Entity = Ctx->EntityManager->Find(Guid);
        if (Entity && !Entity->IsUnit())
        {
            const auto* Name = WowQuestDialogText::ObjectName(Ctx->ConnectionManager->PacketHandler, *Entity);
            if (Name) lua_pushstring(L, TCHAR_TO_UTF8(**Name));
            else if (Entity->IsGameObject()) lua_pushliteral(L, "");
            else lua_pushnil(L);
            return 1;
        }
        if (Entity && !Entity->IsPlayer())
        {
            if (const FString* CreatureName = Ctx->ConnectionManager->PacketHandler.CreatureNameCache.Find(Entity->Entry))
            {
                lua_pushstring(L, TCHAR_TO_UTF8(**CreatureName));
                return 1;
            }
            else
            {
                Ctx->ConnectionManager->SendCreatureQuery(Entity->Entry, Entity->Guid);

                // Return a temporary name until the query response arrives
                lua_pushstring(L, "Unknown");
                return 1;
            }
        }

        // Fallback for unknown entities
        UE_LOG(LogWowLuaStub, Warning, TEXT("UnitName: No entity found for GUID=%llu"), Guid);
        lua_pushstring(L, "Unknown");
    }
    else
    {
        // FrameXML queries empty target and party slots while building the HUD.
        if (!Ctx) { UE_LOG(LogWowLuaStub, Warning, TEXT("UnitName: missing Lua context")); }
        else { UE_LOG(LogWowLuaStub, Verbose, TEXT("UnitName: no active unit for %hs"), unit); }
        lua_pushnil(L);
    }
    return 1;
}

static int L_UnitName(lua_State* L)
{
    const char* Token = luaL_optstring(L, 1, "player");
    const bool bQuestNpc = FCStringAnsi::Stricmp(Token, "questnpc") == 0;
    const int Results = PushUnitName(L, Token, bQuestNpc);
    if (!bQuestNpc) return Results;
    lua_pushnil(L);
    return Results + 1;
}

static int L_UnitLevel(lua_State* L)
{
    FWowEntity* Entity = ResolveUnit(L);
    if (Entity)
        lua_pushnumber(L, Entity->GetLevel());
    else
        lua_pushnumber(L, 0);
    return 1;
}

static int L_UnitHealth(lua_State* L)
{
    FWowEntity* Entity = ResolveUnit(L);
    if (Entity)
    {
        int32 Health = Entity->GetHealth();
        int32 MaxHealth = Entity->GetMaxHealth();

        // If both health and max health are 0 (uninitialized), return 1 to prevent "DEAD" display
        if (Health == 0 && MaxHealth == 0)
        {
            UE_LOG(LogWowLuaStub, Log, TEXT("UnitHealth: Entity GUID=%llu Entry=%u with uninitialized health, returning 1"), Entity->Guid, Entity->Entry);
            lua_pushnumber(L, 1);
        }
        // Also handle the case where MaxHealth is set but Health is 0 - might be a dead unit
        else if (Health == 0 && MaxHealth > 0)
        {
            // This is likely a legitimately dead unit, return actual health (0)
            UE_LOG(LogWowLuaStub, Log, TEXT("UnitHealth: Entity GUID=%llu Entry=%u appears dead, Health=0, MaxHealth=%d"), Entity->Guid, Entity->Entry, MaxHealth);
            lua_pushnumber(L, 0);
        }
        else
        {
            UE_LOG(LogWowLuaStub, Log, TEXT("UnitHealth: Entity GUID=%llu Entry=%u, Health=%d, MaxHealth=%d"), Entity->Guid, Entity->Entry, Health, MaxHealth);
            lua_pushnumber(L, Health);
        }
    }
    else
    {
        UE_LOG(LogWowLuaStub, Warning, TEXT("UnitHealth: No entity found"));
        lua_pushnumber(L, 0);
    }
    return 1;
}

static int L_UnitHealthMax(lua_State* L)
{
    FWowEntity* Entity = ResolveUnit(L);
    if (Entity)
    {
        int32 MaxHealth = Entity->GetMaxHealth();

        // If MaxHealth is 0 (uninitialized), return 1 to prevent division by zero and "DEAD" display
        if (MaxHealth == 0)
        {
            UE_LOG(LogWowLuaStub, Log, TEXT("UnitHealthMax: Entity GUID=%llu Entry=%u with uninitialized MaxHealth, returning 1"), Entity->Guid, Entity->Entry);
            lua_pushnumber(L, 1);
        }
        else
        {
            UE_LOG(LogWowLuaStub, Log, TEXT("UnitHealthMax: Entity GUID=%llu Entry=%u, MaxHealth=%d"), Entity->Guid, Entity->Entry, MaxHealth);
            lua_pushnumber(L, MaxHealth);
        }
    }
    else
    {
        FWowLuaContext* DbgCtx = WowLuaApi::GetContext(L);
        const FString DbgUnit = UTF8_TO_TCHAR(luaL_optstring(L, 1, "player"));
        uint64 DbgGuid = DbgCtx && DbgCtx->EntityManager ? DbgCtx->EntityManager->LocalPlayerGuid : 0;
        int32 DbgCnt = DbgCtx && DbgCtx->EntityManager ? DbgCtx->EntityManager->Num() : -1;
        UE_LOG(LogWowLuaStub, Verbose, TEXT("UnitHealthMax: No entity (unit='%s' lpGuid=%llu entities=%d)"),
            *DbgUnit, DbgGuid, DbgCnt);
        lua_pushnumber(L, 0);
    }
    return 1;
}

static int L_UnitPower(lua_State* L)
{
    FWowEntity* Entity = ResolveUnit(L);
    int32 PowerType = lua_isnoneornil(L, 2) && Entity && Entity->IsUnit()
        ? static_cast<FWowUnitEntity*>(Entity)->GetPowerTypeId() : static_cast<int32>(luaL_optnumber(L, 2, 0));

    if (Entity && Entity->IsUnit())
    {
        FWowUnitEntity* Unit = static_cast<FWowUnitEntity*>(Entity);
        int32 Power = Unit->GetPower(static_cast<uint8>(PowerType));
        if ((PowerType == 1 || PowerType == 6) && !lua_toboolean(L, 3)) Power /= 10;
        lua_pushnumber(L, Power);
    }
    else
    {
        UE_LOG(LogWowLuaStub, Warning, TEXT("UnitPower: No entity found or not a unit, PowerType=%d"), PowerType);
        lua_pushnumber(L, 0);
    }
    return 1;
}

static int L_UnitPowerMax(lua_State* L)
{
    FWowEntity* Entity = ResolveUnit(L);
    int32 PowerType = lua_isnoneornil(L, 2) && Entity && Entity->IsUnit()
        ? static_cast<FWowUnitEntity*>(Entity)->GetPowerTypeId() : static_cast<int32>(luaL_optnumber(L, 2, 0));

    if (Entity && Entity->IsUnit())
    {
        FWowUnitEntity* Unit = static_cast<FWowUnitEntity*>(Entity);
        int32 MaxPower = Unit->GetMaxPower(static_cast<uint8>(PowerType));
        if ((PowerType == 1 || PowerType == 6) && !lua_toboolean(L, 3)) MaxPower /= 10;
        UE_LOG(LogWowLuaStub, Log, TEXT("UnitPowerMax: Entity found, PowerType=%d, MaxPower=%d"), PowerType, MaxPower);
        lua_pushnumber(L, MaxPower);
    }
    else
    {
        UE_LOG(LogWowLuaStub, Verbose, TEXT("UnitPowerMax: No entity found or not a unit, PowerType=%d"), PowerType);
        lua_pushnumber(L, 0);
    }
    return 1;
}

// WoW class ID → (display name, token) — 3.3.5a class IDs
static const char* WowClassNames[] = {
    "Unknown", "Warrior", "Paladin", "Hunter", "Rogue",
    "Priest", "Death Knight", "Shaman", "Mage", "Warlock",
    "Unknown", "Druid"
};
static const char* WowClassTokens[] = {
    "UNKNOWN", "WARRIOR", "PALADIN", "HUNTER", "ROGUE",
    "PRIEST", "DEATHKNIGHT", "SHAMAN", "MAGE", "WARLOCK",
    "UNKNOWN", "DRUID"
};

bool WowLuaApi::PushClassInfo(lua_State* L, uint8 ClassId)
{
    if (ClassId == 0 || ClassId == 10 || ClassId >= UE_ARRAY_COUNT(WowClassNames)) return false;
    lua_pushstring(L, WowClassNames[ClassId]);
    lua_pushstring(L, WowClassTokens[ClassId]);
    return true;
}

static int L_UnitClass(lua_State* L)
{
    FWowEntity* Entity = ResolveUnit(L);
    uint8 ClassId=Entity && Entity->IsUnit()?static_cast<FWowUnitEntity*>(Entity)->GetClassId():0;
    const auto* C=WowLuaApi::GetContext(L);
    if(!ClassId && C && C->ConnectionManager && FCStringAnsi::Stricmp(luaL_optstring(L,1,""),"player")==0)
        for(const auto& Character:C->ConnectionManager->GetCachedCharacters()) if(uint64(Character.Guid)==C->ConnectionManager->PacketHandler.EntityManager.LocalPlayerGuid) {ClassId=Character.Class; break;}
    if (WowLuaApi::PushClassInfo(L, ClassId)) return 2;
    lua_pushnil(L);
    lua_pushnil(L);
    return 2;
}

static int L_UnitRace(lua_State* L)
{
    FWowEntity* Entity = ResolveUnit(L);
    if (Entity && Entity->IsUnit())
    {
        FWowUnitEntity* Unit = static_cast<FWowUnitEntity*>(Entity);
        uint8 RaceId = Unit->GetRaceId();

        // Look up race name from ChrRaces.dbc
        const FChrRacesDbcEntry* RaceEntry = FDbcStore::Get().ChrRaces().GetById(RaceId);
        if (RaceEntry && !RaceEntry->Name.IsEmpty())
        {
            lua_pushstring(L, TCHAR_TO_UTF8(*RaceEntry->Name));
            lua_pushstring(L, TCHAR_TO_UTF8(*RaceEntry->Name));
            return 2;
        }
    }
    lua_pushstring(L, "Human");
    lua_pushstring(L, "Human");
    return 2;
}

static int L_UnitIsDead(lua_State* L)
{
    FWowEntity* Entity = ResolveUnit(L);
    if (Entity)
    {
        // Only consider dead if MaxHealth > 0 (field has been set) AND health <= 0,
        // OR if stand state is explicitly DEAD (byte 0 of BYTES_1 == 7).
        // Uninitialized health fields default to 0 which would falsely report
        // live entities as dead.
        int32 MaxHP = Entity->GetMaxHealth();
        int32 HP = Entity->GetHealth();
        uint8 StandState = Entity->GetFieldByte(UnitField::BYTES_1, 0);
        bool bDead = (MaxHP > 0 && HP <= 0) || StandState == WowStandState::DEAD;
        lua_pushboolean(L, bDead ? 1 : 0);
    }
    else
        lua_pushboolean(L, 0);
    return 1;
}

static int L_UnitIsPlayer(lua_State* L)
{
    FWowEntity* Entity = ResolveUnit(L);
    if (Entity)
        lua_pushboolean(L, Entity->IsPlayer() ? 1 : 0);
    else
        lua_pushboolean(L, 0);
    return 1;
}

static int L_UnitExists(lua_State* L)
{
    uint64 Guid = ResolveUnitGuid(L);
    // A cached player name may select a GUID before the first object update.
    // The target frame cannot read unit fields until the unit is visible.
    const char* Token = lua_tostring(L, 1);
    if (Token && FCStringAnsi::Stricmp(Token, "questnpc") == 0)
    {
        if (Guid) lua_pushinteger(L, 1);
        else lua_pushnil(L);
        return 1;
    }
    if (Guid && Token && !FCStringAnsi::Stricmp(Token, "target") && !ResolveUnit(L))
        Guid = 0;
    if (Guid && Token && !FCStringAnsi::Stricmp(Token, "npc"))
        if (const auto* Entity = ResolveUnit(L); Entity && !Entity->IsUnit()) Guid = 0;
    lua_pushboolean(L, Guid != 0 ? 1 : 0);
    return 1;
}

static int L_UnitGUID(lua_State* L)
{
    const char* Token = luaL_optstring(L, 1, "player");
    const uint64 Guid = FCStringAnsi::Stricmp(Token, "questnpc") == 0
        ? ResolveQuestNpcGuid(WowLuaApi::GetContext(L)) : ResolveUnitGuid(L);
    if (Guid)
    {
        char buf[32];
        snprintf(buf, sizeof(buf), "0x%016llX", static_cast<unsigned long long>(Guid));
        lua_pushstring(L, buf);
    }
    else
    {
        lua_pushnil(L);
    }
    return 1;
}

// Additional Unit API functions
static int L_UnitIsDeadOrGhost(lua_State* L)
{
    FWowEntity* Entity = ResolveUnit(L);
    if (Entity)
    {
        int32 MaxHP = Entity->GetMaxHealth();
        int32 HP = Entity->GetHealth();
        uint8 StandState = Entity->GetFieldByte(UnitField::BYTES_1, 0);
        bool bDead = (MaxHP > 0 && HP <= 0) || StandState == WowStandState::DEAD;
        lua_pushboolean(L, bDead ? 1 : 0);
    }
    else
        lua_pushboolean(L, 0);
    return 1;
}

static int L_UnitIsFriend(lua_State* L)
{
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    FWowEntity* Unit1 = nullptr;
    FWowEntity* Unit2 = nullptr;

    if (lua_gettop(L) >= 2)
    {
        Unit1 = ResolveUnit(L, 1);
        Unit2 = ResolveUnit(L, 2);
    }
    else
    {
        Unit1 = Ctx && Ctx->EntityManager ? Ctx->EntityManager->Find(Ctx->EntityManager->LocalPlayerGuid) : nullptr;
        Unit2 = ResolveUnit(L, 1);
    }

    lua_pushboolean(L, GetUnitRelationship(Ctx, Unit1, Unit2) == EWowUnitRelationship::Friendly ? 1 : 0);
    return 1;
}

static int L_UnitIsEnemy(lua_State* L)
{
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    FWowEntity* Unit1 = nullptr;
    FWowEntity* Unit2 = nullptr;

    if (lua_gettop(L) >= 2)
    {
        Unit1 = ResolveUnit(L, 1);
        Unit2 = ResolveUnit(L, 2);
    }
    else
    {
        Unit1 = Ctx && Ctx->EntityManager ? Ctx->EntityManager->Find(Ctx->EntityManager->LocalPlayerGuid) : nullptr;
        Unit2 = ResolveUnit(L, 1);
    }

    lua_pushboolean(L, GetUnitRelationship(Ctx, Unit1, Unit2) == EWowUnitRelationship::Hostile ? 1 : 0);
    return 1;
}

static int L_UnitAffectingCombat(lua_State* L)
{
    FWowEntity* Entity = ResolveUnit(L);
    if (Entity && Entity->IsUnit())
    {
        FWowUnitEntity* Unit = static_cast<FWowUnitEntity*>(Entity);
        uint32 UnitFlags = Unit->GetUnitFlags();

        // Check UNIT_FLAG_IN_COMBAT flag
        bool InCombat = (UnitFlags & WowUnitFlags::IN_COMBAT) != 0;
        lua_pushboolean(L, InCombat ? 1 : 0);
        return 1;
    }

    lua_pushboolean(L, 0);
    return 1;
}

const FAuraInfo* WowLuaApi::FindUnitAura(lua_State* L,int32 UnitIndex,const char* DefaultFilter)
{
    auto* C=GetContext(L); auto* Entity=ResolveUnit(L,UnitIndex);
    const int32 Index=UnitIndex+1;
    const bool ByName=!lua_isnumber(L,Index) && lua_isstring(L,Index);
    const FString Filter=UTF8_TO_TCHAR(luaL_optstring(L,Index+(ByName?2:1),DefaultFilter));
    const FString Name=ByName?UTF8_TO_TCHAR(lua_tostring(L,Index)):TEXT("");
    int32 Wanted=ByName?1:luaL_checkinteger(L,Index);
    const bool Harmful=Filter.Contains(TEXT("HARMFUL")) || (!Filter.Contains(TEXT("HELPFUL")) && FCStringAnsi::Strcmp(DefaultFilter,"HARMFUL")==0);
    const bool PlayerOnly=Filter.Contains(TEXT("PLAYER"));
    const double Now=FPlatformTime::Seconds();
    if(Entity && Wanted>0) for(const auto& A:Entity->Auras)
    {
        if(!A.bActive || !A.SpellId || bool(A.Flags&0x80)!=Harmful) continue;
        if(PlayerOnly && (!C || !C->EntityManager || A.CasterGuid!=C->EntityManager->LocalPlayerGuid)) continue;
        if(A.DurationMs && A.UpdatedAt+A.RemainingMs/1000.0<=Now) continue;
        const auto* Spell=FDbcStore::Get().Spells().GetById(A.SpellId); if(!Spell || !Spell->HasVisibleAuraIcon()) continue;
        if(ByName && !Spell->SpellName.Equals(Name,ESearchCase::IgnoreCase)) continue;
        if(--Wanted==0) return &A;
    }
    return nullptr;
}

static int PushUnitAura(lua_State* L,const char* DefaultFilter)
{
    if(const auto* Found=WowLuaApi::FindUnitAura(L,1,DefaultFilter))
    {
        const auto& A=*Found;
        const auto* C=WowLuaApi::GetContext(L);
        const auto* Entity=ResolveUnit(L);
        const bool Harmful=(A.Flags&0x80)!=0;
        const auto* Spell=FDbcStore::Get().Spells().GetById(A.SpellId);
        const auto* Icon=FDbcStore::Get().SpellIcons().GetById(Spell->SpellIconID);
        lua_pushstring(L,TCHAR_TO_UTF8(*Spell->SpellName)); lua_pushstring(L,TCHAR_TO_UTF8(*Spell->Rank));
        if(Icon) lua_pushstring(L,TCHAR_TO_UTF8(*Icon->TexturePath)); else lua_pushnil(L);
        lua_pushinteger(L,A.Charges);
        static const char* Dispels[]={nullptr,"Magic","Curse","Disease","Poison",nullptr,nullptr,nullptr,nullptr,"Enrage"};
        if(Spell->Dispel<UE_ARRAY_COUNT(Dispels) && Dispels[Spell->Dispel]) lua_pushstring(L,Dispels[Spell->Dispel]); else lua_pushnil(L);
        lua_pushnumber(L,A.DurationMs/1000.0); lua_pushnumber(L,A.DurationMs?A.UpdatedAt+A.RemainingMs/1000.0:0);
        FString Caster;
        if(C && C->EntityManager && A.CasterGuid==C->EntityManager->LocalPlayerGuid) Caster=TEXT("player");
        else if(A.CasterGuid==Entity->Guid) Caster=UTF8_TO_TCHAR(lua_tostring(L,1));
        if(Caster.IsEmpty()) lua_pushnil(L); else lua_pushstring(L,TCHAR_TO_UTF8(*Caster));
        lua_pushboolean(L,!Harmful && !(Spell->AttributesEx4&0x40)); lua_pushboolean(L,0); lua_pushinteger(L,A.SpellId); return 11;
    }
    lua_pushnil(L); return 1;
}
static int L_UnitBuff(lua_State* L) { return PushUnitAura(L,"HELPFUL"); }
static int L_UnitDebuff(lua_State* L) { return PushUnitAura(L,"HARMFUL"); }
static int L_UnitAura(lua_State* L) { return PushUnitAura(L,"HELPFUL"); }
static int L_GetUnitName(lua_State* L)
{
    // Alias for UnitName
    return L_UnitName(L);
}

static int L_UnitPowerType(lua_State* L)
{
    FWowEntity* Entity = ResolveUnit(L);
    if (Entity && Entity->IsUnit())
    {
        FWowUnitEntity* Unit = static_cast<FWowUnitEntity*>(Entity);
        uint8 PowerType = Unit->GetPowerTypeId();

        // Map power type ID to string
        const char* PowerTypeName = "MANA";
        switch (PowerType)
        {
        case 0: PowerTypeName = "MANA"; break;
        case 1: PowerTypeName = "RAGE"; break;
        case 2: PowerTypeName = "FOCUS"; break;
        case 3: PowerTypeName = "ENERGY"; break;
        case 4: PowerTypeName = "HAPPINESS"; break; // Pet happiness
        case 6: PowerTypeName = "RUNIC_POWER"; break; // Death Knight
        default: PowerTypeName = "MANA"; break;
        }

        lua_pushnumber(L, PowerType);
        lua_pushstring(L, PowerTypeName);
        return 2;
    }
    lua_pushnumber(L, 0);
    lua_pushstring(L, "MANA");
    return 2;
}

FWowEntity* WowLuaApi::ResolveUnitToken(lua_State* L,int32 Index) { return ResolveUnit(L,Index); }

uint64 WowLuaApi::ResolveUnitTokenGuid(lua_State* L, int32 Index)
{
    const char* Token = lua_tostring(L, Index);
    return Token ? ResolveUnitGuidToken(GetContext(L), UTF8_TO_TCHAR(Token)) : 0;
}

static int L_UnitStat(lua_State* L)
{
    // UnitStat(unit, statIndex) → base, stat, posBuff, negBuff
    // statIndex: 1=Strength, 2=Agility, 3=Stamina, 4=Intellect, 5=Spirit
    FWowEntity* Entity = ResolveUnit(L);
    int32 StatIndex = static_cast<int32>(luaL_checknumber(L, 2));

    if (Entity && Entity->IsUnit() && StatIndex >= 1 && StatIndex <= 5)
    {
        FWowUnitEntity* Unit = static_cast<FWowUnitEntity*>(Entity);
        uint32 StatValue = 0;

        switch (StatIndex)
        {
        case 1: StatValue = Unit->GetStrength(); break;
        case 2: StatValue = Unit->GetAgility(); break;
        case 3: StatValue = Unit->GetStamina(); break;
        case 4: StatValue = Unit->GetIntellect(); break;
        case 5: StatValue = Unit->GetSpirit(); break;
        }

        // For now, return the total stat as both base and current
        // TODO: Implement stat calculation to split base/buffs/debuffs
        lua_pushnumber(L, StatValue); // base
        lua_pushnumber(L, StatValue); // stat
        lua_pushnumber(L, 0); // posBuff
        lua_pushnumber(L, 0); // negBuff
    }
    else
    {
        lua_pushnumber(L, 10); // base
        lua_pushnumber(L, 10); // stat
        lua_pushnumber(L, 0); // posBuff
        lua_pushnumber(L, 0); // negBuff
    }
    return 4;
}

static int L_UnitAttackPower(lua_State* L)
{
    // UnitAttackPower(unit) → base, posBuff, negBuff
    FWowEntity* Entity = ResolveUnit(L);
    if (Entity && Entity->IsUnit())
    {
        FWowUnitEntity* Unit = static_cast<FWowUnitEntity*>(Entity);
        int32 AttackPower = Unit->GetAttackPower();

        lua_pushnumber(L, AttackPower); // base
        lua_pushnumber(L, 0); // posBuff (TODO: implement buff/debuff calculation)
        lua_pushnumber(L, 0); // negBuff
    }
    else
    {
        lua_pushnumber(L, 100); // base
        lua_pushnumber(L, 0); // posBuff
        lua_pushnumber(L, 0); // negBuff
    }
    return 3;
}

static int L_UnitRangedAttackPower(lua_State* L)
{
    // UnitRangedAttackPower(unit) → base, posBuff, negBuff
    FWowEntity* Entity = ResolveUnit(L);
    if (Entity && Entity->IsUnit())
    {
        FWowUnitEntity* Unit = static_cast<FWowUnitEntity*>(Entity);
        int32 RangedAttackPower = Unit->GetRangedAttackPower();

        lua_pushnumber(L, RangedAttackPower); // base
        lua_pushnumber(L, 0); // posBuff (TODO: implement buff/debuff calculation)
        lua_pushnumber(L, 0); // negBuff
    }
    else
    {
        lua_pushnumber(L, 50); // base
        lua_pushnumber(L, 0); // posBuff
        lua_pushnumber(L, 0); // negBuff
    }
    return 3;
}

// ─── Locale / client ────────────────────────────────────────────────────────────
static int L_GetLocale(lua_State* L)
{
    lua_pushstring(L, "enUS");
    return 1;
}

static int L_GetLocalizedText(lua_State* L)
{
    const char* Key = luaL_checkstring(L, 1);
    const bool bFemale = lua_tointeger(L, 2) == 3;
    // The client currently reports enUS. Its plural rule selects P1 for
    // everything except one, including an omitted ordinal (-1).
    const bool bPlural = !lua_isnumber(L, 3) || lua_tointeger(L, 3) != 1;
    const auto TryString = [L, Key](const char* Suffix)
    {
        lua_pushfstring(L, "%s%s", Key, Suffix);
        lua_rawget(L, LUA_GLOBALSINDEX);
        if (lua_type(L, -1) == LUA_TSTRING) return true;
        lua_pop(L, 1);
        return false;
    };
    if (bPlural && bFemale && TryString("_P1_FEMALE")) return 1;
    if (bPlural && TryString("_P1")) return 1;
    if (bFemale && TryString("_FEMALE")) return 1;
    if (!TryString("")) lua_pushliteral(L, "");
    return 1;
}

static int L_GetBuildInfo(lua_State* L)
{
    lua_pushstring(L, "3.3.5");     // version
    lua_pushnumber(L, 12340);        // build
    lua_pushstring(L, "Dec 12 2009"); // date
    lua_pushnumber(L, 30300);        // tocversion
    return 4;
}

static int L_GetRealmName(lua_State* L)
{
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    if (Ctx && Ctx->ConnectionManager)
    {
        // Get realm name from the currently connected realm
        const TArray<FWowRealmInfo>& CachedRealms = Ctx->ConnectionManager->GetCachedRealms();
        if (CachedRealms.Num() > 0)
        {
            // For now, return the first cached realm name
            // In a full implementation, we'd track which realm was selected
            lua_pushstring(L, TCHAR_TO_UTF8(*CachedRealms[0].Name));
        }
        else
        {
            lua_pushstring(L, "WowUnreal");
        }
    }
    else
    {
        lua_pushstring(L, "WowUnreal");
    }
    return 1;
}

static int L_GetServerTime(lua_State* L)
{
    // Return current time as Unix timestamp
    lua_pushnumber(L, FPlatformTime::Seconds());
    return 1;
}

static int L_GetGameTime(lua_State* L)
{
    int32 Minutes = 0;
    const auto* Context = WowLuaApi::GetContext(L);
    if (Context && Context->ConnectionManager && Context->ConnectionManager->PacketHandler.RealmClock.IsSet())
        Minutes = FMath::FloorToInt(Context->ConnectionManager->PacketHandler.RealmClock->MinutesAt(FPlatformTime::Seconds()));
    else
    {
        const FDateTime Now = FDateTime::Now();
        Minutes = Now.GetHour() * 60 + Now.GetMinute();
    }
    lua_pushnumber(L, Minutes / 60);
    lua_pushnumber(L, Minutes % 60);
    return 2;
}

// ─── Screen / resolution ────────────────────────────────────────────────────────
// WoW returns screen dimensions in UI coordinate units (height is always 768 base,
// width varies with aspect ratio).  Addons use these to position frames correctly.
static int L_GetCursorPosition(lua_State* L)
{
    if(const auto* C=WowLuaApi::GetContext(L); C && C->FrameManager)
    {
        auto& Frames=*C->FrameManager;
        const auto Root=Frames.GetLayoutRect(Frames.FindFrame(TEXT("UIParent")));
        const FVector2D Pointer=Frames.GetPointerPosition()/Frames.GetScreenScale();
        // The pointer is viewport-local, while WoW uses a bottom-left origin.
        // FrameXML divides this position by the target's inherited layout scale.
        lua_pushnumber(L,Pointer.X);
        lua_pushnumber(L,Root.W-Pointer.Y);
    }
    else {lua_pushnumber(L,0); lua_pushnumber(L,0);}
    return 2;
}
static int L_GetScreenWidth(lua_State* L)
{
    if (const auto* C = WowLuaApi::GetContext(L); C && C->FrameManager)
    {
        auto& Frames = *C->FrameManager;
        const int64 Root = Frames.FindFrame(TEXT("UIParent"));
        lua_pushnumber(L, Frames.GetLayoutRect(Root).Z / Frames.GetEffectiveFrameScale(Root));
        return 1;
    }
    FVector2D Size(1920, 1080);
    if (GEngine && GEngine->GameViewport)
    {
        GEngine->GameViewport->GetViewportSize(Size);
    }
    // Convert to WoW UI units: width = viewport_width / (viewport_height / 768)
    float UIScale = Size.Y / 768.0f;
    lua_pushnumber(L, Size.X / UIScale);
    return 1;
}

static int L_GetScreenHeight(lua_State* L)
{
    if (const auto* C = WowLuaApi::GetContext(L); C && C->FrameManager)
    {
        auto& Frames = *C->FrameManager;
        const int64 Root = Frames.FindFrame(TEXT("UIParent"));
        lua_pushnumber(L, Frames.GetLayoutRect(Root).W / Frames.GetEffectiveFrameScale(Root));
        return 1;
    }
    // WoW's base UI height is always 768 units
    lua_pushnumber(L, 768.0);
    return 1;
}

// ─── Chat ─────────────────────────────────────────────────────────────────────
namespace
{
uint32 DefaultChatLanguage(const FWowPlayerEntity* Player)
{
    const uint8 Race = Player ? Player->GetRaceId() : 1;
    if (const auto* Entry = FDbcStore::Get().ChrRaces().GetById(Race))
        return Entry->BaseLanguage;
    // Keep chat packet defaults in test and offline contexts without DBC data.
    return (Race == 1 || Race == 3 || Race == 4 || Race == 7 || Race == 11) ? 7 : 1;
}

TArray<uint32> KnownChatLanguages(lua_State* L, const FWowPlayerEntity& Player)
{
    TArray<uint32> Known;
    const auto* Context = WowLuaApi::GetContext(L);
    if (!Context || !Context->ConnectionManager) return Known;
    const auto Ranks = WowChatLanguage::SkillRanks(Player, Context->ConnectionManager->PacketHandler.KnownSpells);
    for (const auto& Language : FDbcStore::Get().ChatLanguages())
        if (Ranks.Contains(Language.Id)) Known.Add(Language.Id);
    return Known;
}

const FWowPlayerEntity* ChatPlayer(lua_State* L)
{
    const auto* Context = WowLuaApi::GetContext(L);
    return Context && Context->EntityManager ? Context->EntityManager->GetLocalPlayer() : nullptr;
}
}

void WowLuaApi::UpdateChatLanguages(lua_State* L)
{
    auto* Context = GetContext(L);
    if (!Context || !Context->EventSystem) return;
    const auto* Player = ChatPlayer(L);
    if (!Player)
    {
        Context->PublishedChatLanguages.Reset();
        return;
    }
    if (!FDbcStore::Get().AreChatLanguagesReady()) return;
    TArray<uint32> Languages = KnownChatLanguages(L, *Player);
    if (Context->PublishedChatLanguages == Languages) return;
    Context->PublishedChatLanguages = MoveTemp(Languages);
    Context->EventSystem->FireEvent(TEXT("LANGUAGE_LIST_CHANGED"));
}

static int L_SendChatMessage(lua_State* L)
{
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    if (Ctx && Ctx->ConnectionManager)
    {
        const char* msg = luaL_optstring(L, 1, "");
        const char* chatType = luaL_optstring(L, 2, "SAY");
        int32 Type = 1; // SAY
        if (strcmp(chatType, "YELL") == 0) Type = 6;
        else if (strcmp(chatType, "PARTY") == 0) Type = 2;
        else if (strcmp(chatType, "RAID") == 0) Type = 3;
        else if (strcmp(chatType, "GUILD") == 0) Type = 4;
        else if (strcmp(chatType, "OFFICER") == 0) Type = 5;
        else if (strcmp(chatType, "WHISPER") == 0) Type = 7;
        else if (strcmp(chatType, "EMOTE") == 0) Type = 10;
        else if (strcmp(chatType, "CHANNEL") == 0) Type = 17;
        else if (strcmp(chatType, "RAID_WARNING") == 0) Type = 40;
        else if (strcmp(chatType, "AFK") == 0) Type = UWowConnectionManager::ChatTypeAFK;
        else if (strcmp(chatType, "DND") == 0) Type = UWowConnectionManager::ChatTypeDND;
        else if (strcmp(chatType,"SAY")!=0) return 0;
        const auto* Player = ChatPlayer(L);
        int32 Language = int32(DefaultChatLanguage(Player));
        if (lua_isnumber(L, 3))
            Language = lua_tointeger(L, 3);
        else if (lua_type(L, 3) == LUA_TSTRING)
        {
            const char* Name = lua_tostring(L, 3);
            const auto* Match = FDbcStore::Get().ChatLanguages().FindByPredicate([Name](const auto& Entry)
            {
                return Entry.Name.Equals(UTF8_TO_TCHAR(Name), ESearchCase::IgnoreCase);
            });
            if (!Match) return luaL_error(L, "SendChatMessage(): Unknown language");
            if (!Player || (Match->Id != uint32(Language) && !KnownChatLanguages(L, *Player).Contains(Match->Id)))
            {
                if (Ctx->EventSystem)
                    Ctx->EventSystem->FireChatMessage(0, 0, 0, {},
                        Ctx->EventSystem->ResolveText(TEXT("ERR_CANT_SPEAK_LANGAGE")), {});
                return 0;
            }
            Language = int32(Match->Id);
        }
        Ctx->ConnectionManager->SendChatMessage(UTF8_TO_TCHAR(msg),Type,UTF8_TO_TCHAR(luaL_optstring(L,4,"")),Language);
    }
    return 0;
}

static int L_DoEmote(lua_State* L)
{
    const FString Token = UTF8_TO_TCHAR(luaL_checkstring(L, 1));
    const FString Target = UTF8_TO_TCHAR(luaL_optstring(L, 2, ""));
    const auto* Ctx = WowLuaApi::GetContext(L);
    if (!Ctx || !Ctx->ConnectionManager || !Ctx->EntityManager) return 0;

    const auto* Emote = FDbcStore::Get().EmotesText().GetAll().FindByPredicate([&Token](const FEmotesTextDbcEntry& Entry)
    {
        return Entry.Name.Equals(Token, ESearchCase::IgnoreCase);
    });
    if (!Emote) return 0;

    uint64 TargetGuid = Ctx->ConnectionManager->GetTargetGuid();
    if (!Target.IsEmpty() && Target[0] != TEXT('%'))
    {
        const uint64 NamedGuid = ResolveGuidByName(Ctx, Target);
        TargetGuid = Ctx->EntityManager->FindPlayer(NamedGuid) ? NamedGuid : 0;
    }
    if (TargetGuid == Ctx->EntityManager->LocalPlayerGuid) TargetGuid = 0;

    Ctx->ConnectionManager->SendTextEmote(Emote->ID, TargetGuid);
    return 0;
}

static int L_GetNumLanguages(lua_State* L)
{
    const auto* Player = ChatPlayer(L);
    if (!Player) return 0;
    lua_pushinteger(L, KnownChatLanguages(L, *Player).Num());
    return 1;
}

static int L_GetDefaultLanguage(lua_State* L)
{
    const auto* Player = ChatPlayer(L);
    if (!Player) return 0;
    const auto* Language = FDbcStore::Get().ChatLanguage(DefaultChatLanguage(Player));
    if (!Language) return 0;
    lua_pushstring(L, TCHAR_TO_UTF8(*Language->Name));
    return 1;
}

static int L_GetLanguageByIndex(lua_State* L)
{
    const double Index = luaL_checknumber(L, 1);
    const auto* Player = ChatPlayer(L);
    if (!Player) return 0;
    const TArray<uint32> Known = KnownChatLanguages(L, *Player);
    if (!FMath::IsFinite(Index) || Index < 1 || Index >= Known.Num() + 1) return 0;
    const auto* Language = FDbcStore::Get().ChatLanguage(Known[int32(Index) - 1]);
    if (!Language) return 0;
    lua_pushstring(L, TCHAR_TO_UTF8(*Language->Name));
    return 1;
}

// ─── Action bar functions ───────────────────────────────────────────────────────
// Helper: safely read action slot from arg 1, returns -1 if nil
static int32 SafeActionSlot(lua_State* L)
{
    if (lua_isnil(L, 1) || lua_isnone(L, 1)) return -1;
    return static_cast<int32>(lua_tonumber(L, 1)) - 1; // Convert 1-based to 0-based
}

static const FWowPetActionSlot* VehicleActionAt(const UWowConnectionManager* Connection, int32 Slot)
{
    return Connection && Slot >= UWowConnectionManager::VehicleActionStart &&
        Slot < UWowConnectionManager::VehicleActionStart + UWowConnectionManager::VehicleActionCount
        ? Connection->PacketHandler.GetControlledVehicleActionSlot(Slot - UWowConnectionManager::VehicleActionStart)
        : nullptr;
}

static int32 SafePetActionSlot(lua_State* L)
{
    if (lua_isnil(L, 1) || lua_isnone(L, 1)) return -1;
    return static_cast<int32>(lua_tonumber(L, 1)) - 1; // Convert 1-based to 0-based
}

static const FWowPetActionBarState* GetPetActionBarState(lua_State* L)
{
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    return (Ctx && Ctx->ConnectionManager) ? &Ctx->ConnectionManager->PacketHandler.PetActionBar : nullptr;
}

static FString GetSpellIconTexturePath(uint32 SpellId)
{
    const FSpellDbcEntry* SpellEntry = FDbcStore::Get().Spells().GetById(SpellId);
    if (!SpellEntry)
    {
        return TEXT("Interface\\Icons\\INV_Misc_QuestionMark");
    }

    const FSpellIconDbcEntry* IconEntry = FDbcStore::Get().SpellIcons().GetById(SpellEntry->SpellIconID);
    return (IconEntry && !IconEntry->TexturePath.IsEmpty())
        ? IconEntry->TexturePath
        : TEXT("Interface\\Icons\\INV_Misc_QuestionMark");
}

FString WowPetActionUi::TexturePath(const FWowPetActionSlot& Slot)
{
    if (Slot.IsSpell() && Slot.ActionId != 0)
    {
        return GetSpellIconTexturePath(Slot.ActionId);
    }

    if (Slot.IsCommand())
    {
        switch (Slot.ActionId)
        {
        case WowPetCommand::ATTACK: return TEXT("Interface\\Icons\\Ability_GhoulFrenzy");
        case WowPetCommand::FOLLOW: return TEXT("Interface\\Icons\\Ability_Tracking");
        case WowPetCommand::STAY: return TEXT("Interface\\Icons\\Spell_Nature_TimeStop");
        case WowPetCommand::ABANDON: return TEXT("Interface\\Icons\\Spell_Shadow_Teleport");
        default: break;
        }
    }

    if (Slot.IsReaction())
    {
        switch (Slot.ActionId)
        {
        case WowPetReactState::AGGRESSIVE: return TEXT("Interface\\Icons\\Ability_Racial_BloodRage");
        case WowPetReactState::DEFENSIVE: return TEXT("Interface\\Icons\\Ability_Defend");
        case WowPetReactState::PASSIVE: return TEXT("Interface\\Icons\\Ability_Seal");
        default: break;
        }
    }

    return TEXT("Interface\\Icons\\INV_Misc_QuestionMark");
}

static bool IsPetActionActive(const FWowPetActionBarState& PetActionBar, const FWowPetActionSlot& Slot)
{
    if (Slot.IsReaction())
    {
        return PetActionBar.ReactState == Slot.ActionId;
    }

    if (Slot.IsCommand())
    {
        return PetActionBar.CommandState == Slot.ActionId;
    }

    return false;
}

static bool ResolveSpellBookSpellId(lua_State* L, int32 SpellIndexOrId, const char* BookType, uint32& OutSpellId)
{
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    if (!Ctx || !Ctx->ConnectionManager || strcmp(BookType, "spell") != 0)
    {
        return false;
    }

    const TSet<uint32>& KnownSpells = Ctx->ConnectionManager->PacketHandler.KnownSpells;
    if (KnownSpells.Contains(static_cast<uint32>(SpellIndexOrId)))
    {
        OutSpellId = static_cast<uint32>(SpellIndexOrId);
        return true;
    }

    if (SpellIndexOrId <= 0 || SpellIndexOrId > KnownSpells.Num())
    {
        return false;
    }

    TArray<uint32> SpellArray = KnownSpells.Array();
    SpellArray.Sort();
    OutSpellId = SpellArray[SpellIndexOrId - 1];
    return true;
}

static int L_PickupAction(lua_State* L)
{
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    const int32 Slot = SafeActionSlot(L);
    if (Ctx && Ctx->ConnectionManager && Slot >= 0)
    {
        Ctx->ConnectionManager->PickupActionCursor(Slot);
    }
    return 0;
}

static int L_PlaceAction(lua_State* L)
{
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    const int32 Slot = SafeActionSlot(L);
    if (Ctx && Ctx->ConnectionManager && Slot >= 0)
    {
        Ctx->ConnectionManager->PlaceCursorIntoActionSlot(Slot);
    }
    return 0;
}

static int L_PickupSpell(lua_State* L)
{
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    const int32 SpellIndexOrId = static_cast<int32>(luaL_checknumber(L, 1));
    const char* BookType = luaL_optstring(L, 2, "spell");
    uint32 SpellId = 0;

    if (Ctx && Ctx->ConnectionManager && ResolveSpellBookSpellId(L, SpellIndexOrId, BookType, SpellId))
    {
        Ctx->ConnectionManager->PickupSpellCursor(static_cast<int32>(SpellId), UTF8_TO_TCHAR(BookType));
    }

    return 0;
}

static int L_GetCursorInfo(lua_State* L)
{
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    uint32 Count = 0;
    if (const auto* Item = WowLuaApi::GetGuildBankItemCursor(Ctx, Count))
    {
        lua_pushliteral(L, "item");
        lua_pushinteger(L, Item->ItemId);
        lua_pushstring(L, TCHAR_TO_UTF8(*WowLuaApi::ItemLinkForUi(Ctx, *Item)));
        return 3;
    }
    FString Type;
    FString Detail;
    int32 Id = 0;

    if (Ctx && Ctx->ConnectionManager && Ctx->ConnectionManager->GetCursorInfo(Type, Id, Detail))
    {
        if (Type == TEXT("spell")) return WowLuaApi::PushCursorSpellInfo(L, Id);
        lua_pushstring(L, TCHAR_TO_UTF8(*Type));
        if (Type == TEXT("equipmentset"))
        {
            lua_pushstring(L, TCHAR_TO_UTF8(*Detail));
            return 2;
        }
        lua_pushnumber(L, Id);
        if (!Detail.IsEmpty())
        {
            lua_pushstring(L, TCHAR_TO_UTF8(*Detail));
            return 3;
        }
        return 2;
    }

    return 0;
}

static int L_ClearCursor(lua_State* L)
{
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    WowLuaApi::ClearGuildBankItemCursor(Ctx);
    if (Ctx && Ctx->ConnectionManager)
    {
        Ctx->ConnectionManager->ClearCursorPayload();
    }
    return 0;
}

static int L_CursorHasSpell(lua_State* L)
{
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    const bool bHasSpell = Ctx && Ctx->ConnectionManager && Ctx->ConnectionManager->HasCursorSpellPayload();
    lua_pushboolean(L, bHasSpell);
    return 1;
}

static FString GetModifiedClickBindingName(const char* Action)
{
    if (strcmp(Action, "CHATLINK") == 0) return TEXT("SHIFT");
    if (strcmp(Action, "SELFCAST") == 0) return TEXT("ALT");
    if (strcmp(Action, "FOCUSCAST") == 0) return TEXT("CTRL");
    if (strcmp(Action, "AUTOLOOTTOGGLE") == 0) return TEXT("SHIFT");
    if (strcmp(Action, "COMPAREITEMS") == 0) return TEXT("SHIFT");
    if (strcmp(Action, "OPENALLBAGS") == 0) return TEXT("SHIFT");
    if (strcmp(Action, "QUESTWATCHTOGGLE") == 0) return TEXT("SHIFT");
    if (strcmp(Action, "DRESSUP") == 0) return TEXT("CTRL");
    if (strcmp(Action, "PICKUPACTION") == 0) return TEXT("SHIFT");
    return TEXT("NONE");
}

static bool IsModifierBindingPressed(const FString& BindingName)
{
    if (!FSlateApplication::IsInitialized())
    {
        return false;
    }

    const FModifierKeysState Modifiers = FSlateApplication::Get().GetModifierKeys();
    if (BindingName == TEXT("SHIFT")) return Modifiers.IsShiftDown();
    if (BindingName == TEXT("CTRL")) return Modifiers.IsControlDown();
    if (BindingName == TEXT("ALT")) return Modifiers.IsAltDown();
    return false;
}

static int L_GetModifiedClick(lua_State* L)
{
    const char* Action = luaL_optstring(L, 1, "");
    const FString BindingName = GetModifiedClickBindingName(Action);
    lua_pushstring(L, TCHAR_TO_UTF8(*BindingName));
    return 1;
}

static int L_IsModifiedClick(lua_State* L)
{
    if (lua_isnoneornil(L, 1))
    {
        bool bAnyModifier = false;
        if (FSlateApplication::IsInitialized())
        {
            const FModifierKeysState Modifiers = FSlateApplication::Get().GetModifierKeys();
            bAnyModifier = Modifiers.IsShiftDown() || Modifiers.IsControlDown() || Modifiers.IsAltDown();
        }
        lua_pushboolean(L, bAnyModifier);
        return 1;
    }

    const char* Action = luaL_optstring(L, 1, "");
    const FString BindingName = GetModifiedClickBindingName(Action);
    lua_pushboolean(L, IsModifierBindingPressed(BindingName));
    return 1;
}

static int L_HasAction(lua_State* L)
{
    const auto* Ctx = WowLuaApi::GetContext(L);
    lua_pushboolean(L, Ctx && Ctx->ConnectionManager && Ctx->ConnectionManager->GetActionSlotData(SafeActionSlot(L)) != 0);
    return 1;
}

static int L_GetActionInfo(lua_State* L)
{
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    int32 Slot = SafeActionSlot(L);

    if (Ctx && Ctx->ConnectionManager && Slot >= 0 && Slot < 144)
    {
        if (const auto* Vehicle = VehicleActionAt(Ctx->ConnectionManager, Slot))
        {
            lua_pushliteral(L, "spell");
            lua_pushinteger(L, Ctx->ConnectionManager->PacketHandler.PetActionBar.KnownSpells.Find(Vehicle->ActionId) + 1);
            lua_pushliteral(L, "pet");
            lua_pushinteger(L, Vehicle->ActionId);
            return 4;
        }
        if (const uint32 ActionData = Ctx->ConnectionManager->GetActionSlotData(Slot))
        {
            uint8 ActionType = (ActionData >> 24) & 0xFF;
            uint32 ActionId = ActionData & 0x00FFFFFF;

            switch (ActionType)
            {
            case 0: // Spell
                if (WowLuaApi::PushCompanionSpellInfo(L, ActionId))
                {
                    lua_pushinteger(L, ActionId);
                    return 4;
                }
                lua_pushstring(L, "spell");
                lua_pushnumber(L, ActionId);
                return 2;
            case 64: // Macro
                lua_pushstring(L, "macro");
                lua_pushnumber(L, ActionId);
                return 2;
            case 128: // Item
                lua_pushstring(L, "item");
                lua_pushnumber(L, ActionId);
                return 2;
            case FWowEquipmentSet::ActionType:
                if (const auto* Set = Ctx->ConnectionManager->PacketHandler.FindEquipmentSet(ActionId))
                {
                    lua_pushliteral(L, "equipmentset");
                    lua_pushstring(L, TCHAR_TO_UTF8(*Set->Name));
                    return 2;
                }
                return 0;
            default:
                lua_pushstring(L, "unknown");
                lua_pushnumber(L, ActionId);
                return 2;
            }
        }
    }

    lua_pushnil(L);
    return 1;
}

static int L_GetActionTexture(lua_State* L)
{
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    if (lua_isnil(L, 1) || lua_isnone(L, 1)) { lua_pushnil(L); return 1; }
    int32 Slot = SafeActionSlot(L);

    if (Ctx && Ctx->ConnectionManager && Slot >= 0 && Slot < 144)
    {
        if (const uint32 ActionData = Ctx->ConnectionManager->GetActionSlotData(Slot))
        {
            uint8 ActionType = (ActionData >> 24) & 0xFF;
            uint32 ActionId = ActionData & 0x00FFFFFF;

            if (ActionType == 0) // Spell
            {
                const FString Icon = WowLuaApi::SpellIconForUi(Ctx, ActionId);
                lua_pushstring(L, Icon.IsEmpty() ? "Interface\\Icons\\INV_Misc_QuestionMark" : TCHAR_TO_UTF8(*Icon));
                return 1;
            }
            else if (ActionType == 128) // Item
            {
                // TODO: Look up item icon from Item.dbc
                lua_pushstring(L, "Interface\\Icons\\INV_Misc_QuestionMark");
                return 1;
            }
        }
    }

    lua_pushnil(L);
    return 1;
}

static int L_UseAction(lua_State* L)
{
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    int32 Slot = SafeActionSlot(L);

    if (Ctx && Ctx->ConnectionManager && Slot >= 0 && Slot < 144)
    {
        uint64 ExplicitTarget = 0;
        const char* Unit = lua_tostring(L, 2);
        if (Unit && *Unit)
        {
            ExplicitTarget = ResolveUnitGuid(L, 2);
            if (!ExplicitTarget) return 0;
        }
        Ctx->ConnectionManager->UseActionSlot(Slot, ExplicitTarget);
    }

    return 0;
}

static int L_GetActionCount(lua_State* L)
{
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    int32 Slot = SafeActionSlot(L);

    if (Ctx && Ctx->ConnectionManager && Slot >= 0 && Slot < 144)
    {
        if (const uint32 ActionData = Ctx->ConnectionManager->GetActionSlotData(Slot))
        {
            uint8 ActionType = (ActionData >> 24) & 0xFF;
            uint32 ActionId = ActionData & 0x00FFFFFF;

            if (ActionType == 128) // Item
            {
                // Find the item in player's inventory and return its stack count
                if (Ctx->EntityManager)
                {
                    FWowPlayerEntity* Player = Ctx->EntityManager->GetLocalPlayer();
                    if (Player)
                    {
                        // Check backpack slots (0-15)
                        for (uint8 SlotIndex = 0; SlotIndex < 16; ++SlotIndex)
                        {
                            uint64 ItemGuid = Player->GetBackpackItemGuid(SlotIndex);
                            if (ItemGuid != 0)
                            {
                                FWowItemEntity* Item = Ctx->EntityManager->FindItem(ItemGuid);
                                if (Item && Item->Entry == ActionId)
                                {
                                    lua_pushnumber(L, Item->GetStackCount());
                                    return 1;
                                }
                            }
                        }

                        // TODO: Check bag slots as well for complete implementation
                    }
                }
            }
        }
    }

    lua_pushnumber(L, 0);
    return 1;
}

static int L_GetActionCooldown(lua_State* L)
{
    const auto* Ctx = WowLuaApi::GetContext(L);
    const int32 Slot = SafeActionSlot(L);
    uint32 SpellId = 0;
    if (Ctx && Ctx->ConnectionManager && Slot < 144)
    {
        const uint32 Action = Ctx->ConnectionManager->GetActionSlotData(Slot);
        if ((Action >> 24) == 0) SpellId = Action & 0x00FFFFFF;
    }
    return WowLuaApi::PushSpellCooldown(L, SpellId, true);
}

static int L_PetHasActionBar(lua_State* L)
{
    const auto* Ctx = WowLuaApi::GetContext(L);
    const FWowPetActionBarState* PetActionBar = GetPetActionBarState(L);
    lua_pushboolean(L, PetActionBar && PetActionBar->HasActionBar() &&
        !Ctx->ConnectionManager->PacketHandler.HasControlledVehicleActionBar());
    return 1;
}

static int L_GetPetActionsUsable(lua_State* L)
{
    const auto* Context = WowLuaApi::GetContext(L);
    const auto* Connection = Context ? Context->ConnectionManager : nullptr;
    lua_pushboolean(L, Connection && Connection->CanUsePetActions());
    return 1;
}

static int L_GetPetActionInfo(lua_State* L)
{
    const double Index = luaL_checknumber(L, 1);
    const FWowPetActionBarState* PetActionBar = GetPetActionBarState(L);
    const FWowPetActionSlot* Slot = PetActionBar && PetActionBar->HasActionBar() && Index >= 1 && Index < WOW_PET_ACTION_SLOT_COUNT + 1
        ? PetActionBar->GetSlot(static_cast<int32>(Index) - 1) : nullptr;
    if (!Slot || !Slot->IsUsable())
    {
        for (int32 Value = 0; Value < 7; ++Value) lua_pushnil(L);
        return 7;
    }

    const auto PushFlag = [L](bool bValue)
    {
        if (bValue) lua_pushnumber(L, 1);
        else lua_pushnil(L);
    };
    if (Slot->IsCommand() || Slot->IsReaction())
    {
        static constexpr const char* Orders[] = {"WAIT", "FOLLOW", "ATTACK", "DISMISS"};
        static constexpr const char* Modes[] = {"PASSIVE", "DEFENSIVE", "AGGRESSIVE"};
        const bool bOrder = Slot->IsCommand();
        if (Slot->ActionId >= (bOrder ? UE_ARRAY_COUNT(Orders) : UE_ARRAY_COUNT(Modes)))
        {
            for (int32 Value = 0; Value < 7; ++Value) lua_pushnil(L);
            return 7;
        }
        const char* Token = bOrder ? Orders[Slot->ActionId] : Modes[Slot->ActionId];
        lua_pushfstring(L, bOrder ? "PET_ACTION_%s" : "PET_MODE_%s", Token);
        lua_pushnil(L);
        lua_pushfstring(L, "PET_%s_TEXTURE", Token);
        lua_pushnumber(L, 1);
        PushFlag(IsPetActionActive(*PetActionBar, *Slot));
        lua_pushnil(L);
        lua_pushnil(L);
        return 7;
    }

    const auto& Dbc = FDbcStore::Get();
    const auto* Spell = Dbc.Spells().GetById(Slot->ActionId);
    auto* Entities = WowLuaApi::GetContext(L)->EntityManager;
    const auto* Caster = Entities ? Entities->FindUnit(PetActionBar->PetGuid) : nullptr;
    const bool bActive = Caster && Caster->Auras.ContainsByPredicate([Slot](const FAuraInfo& Aura)
    {
        return Aura.bActive && Aura.SpellId == Slot->ActionId;
    });
    const auto* Icon = Spell ? Dbc.SpellIcons().GetById(bActive && Spell->ActiveIconID ? Spell->ActiveIconID : Spell->SpellIconID) : nullptr;
    if (Spell)
    {
        lua_pushstring(L, TCHAR_TO_UTF8(*Spell->SpellName));
        lua_pushstring(L, TCHAR_TO_UTF8(*Spell->Rank));
    }
    else
    {
        lua_pushnil(L);
        lua_pushnil(L);
    }
    if (Icon) lua_pushstring(L, TCHAR_TO_UTF8(*Icon->TexturePath));
    else lua_pushnil(L);
    lua_pushnil(L); // isToken
    lua_pushnil(L); // isActive is reported for commands and reactions.
    PushFlag(Spell && Slot->IsAutocastCapable());
    PushFlag(Spell && Slot->IsAutocastEnabled());
    return 7;
}

static int L_GetPetActionTexture(lua_State* L)
{
    const FWowPetActionBarState* PetActionBar = GetPetActionBarState(L);
    const int32 SlotIndex = SafePetActionSlot(L);
    const FWowPetActionSlot* Slot = (PetActionBar && SlotIndex >= 0) ? PetActionBar->GetSlot(SlotIndex) : nullptr;
    if (!Slot || !Slot->IsUsable())
    {
        lua_pushnil(L);
        return 1;
    }

    const FString TexturePath = WowPetActionUi::TexturePath(*Slot);
    lua_pushstring(L, TCHAR_TO_UTF8(*TexturePath));
    return 1;
}

static int L_GetPetActionCooldown(lua_State* L)
{
    const FWowPetActionBarState* PetActionBar = GetPetActionBarState(L);
    const int32 SlotIndex = SafePetActionSlot(L);
    const FWowPetActionSlot* Slot = (PetActionBar && SlotIndex >= 0) ? PetActionBar->GetSlot(SlotIndex) : nullptr;
    return WowLuaApi::PushPetSpellCooldown(L, Slot && Slot->IsSpell() ? Slot->ActionId : 0);
}

static int L_GetPetActionSlotUsable(lua_State* L)
{
    const auto* Context = WowLuaApi::GetContext(L);
    const auto* Connection = Context ? Context->ConnectionManager : nullptr;
    const int32 SlotIndex = SafePetActionSlot(L);
    lua_pushboolean(L, Connection && SlotIndex >= 0 && Connection->CanUsePetActionBarSlot(SlotIndex));
    return 1;
}

static int L_IsPetAttackAction(lua_State* L)
{
    const FWowPetActionBarState* PetActionBar = GetPetActionBarState(L);
    const int32 SlotIndex = SafePetActionSlot(L);
    const FWowPetActionSlot* Slot = (PetActionBar && SlotIndex >= 0) ? PetActionBar->GetSlot(SlotIndex) : nullptr;
    lua_pushboolean(L, Slot && Slot->IsCommand() && Slot->ActionId == WowPetCommand::ATTACK);
    return 1;
}

static int SendPetControl(lua_State* L, uint8 Type, uint32 Action)
{
    const auto* Context = WowLuaApi::GetContext(L);
    if (Context && Context->ConnectionManager) Context->ConnectionManager->SendPetCommand(Type, Action);
    return 0;
}

static bool TargetOptionBool(lua_State* L, int32 Index)
{
    if (lua_type(L, Index) == LUA_TBOOLEAN) return lua_toboolean(L, Index) != 0;
    if (lua_type(L, Index) == LUA_TNUMBER) return lua_tointeger(L, Index) != 0;
    const char* Value = lua_tostring(L, Index);
    if (!Value) return false;
    const char First = Value[0];
    return (First >= '1' && First <= '9') || First == 'T' || First == 't' || First == 'Y' || First == 'y'
        || FCStringAnsi::Stricmp(Value, "on") == 0 || FCStringAnsi::Stricmp(Value, "enabled") == 0;
}

static const FWowUnitEntity* FindNamedUnit(const FWowLuaContext& Context, const FString& Name, bool bExact,
    TFunctionRef<bool(const FWowUnitEntity*)> Accept)
{
    const auto& Handler = Context.ConnectionManager->PacketHandler;
    auto& Entities = *Context.EntityManager;
    const auto* Player = Entities.GetLocalPlayer();
    if (!Player || Name.IsEmpty()) return nullptr;
    if (const uint64 Guid = ResolveUnitGuidToken(&Context, Name, false))
    {
        const auto* Unit = Entities.FindUnit(Guid);
        return Unit && Accept(Unit) ? Unit : nullptr;
    }

    if (Name.Equals(TEXT("target"), ESearchCase::IgnoreCase) || Name.Equals(TEXT("focus"), ESearchCase::IgnoreCase))
        return nullptr;

    const FWowUnitEntity* Closest = nullptr;
    double Best = 0;
    for (const auto& Pair : Entities.GetAll())
    {
        const auto* Candidate = Pair.Value.Get();
        if (!Candidate || !Candidate->IsUnit()) continue;
        const FString* Label = Candidate->IsPlayer() ? Handler.PlayerNameCache.Find(Pair.Key)
            : Handler.CreatureNameCache.Find(Candidate->Entry);
        if (!Label || !(bExact ? Label->Equals(Name, ESearchCase::IgnoreCase)
                               : Label->StartsWith(Name, ESearchCase::IgnoreCase))) continue;
        const auto* Unit = static_cast<const FWowUnitEntity*>(Candidate);
        if (!Accept(Unit)) continue;
        // Prefer live objects over corpses. An explicit unit token bypasses name ranking.
        const double Distance = FVector::DistSquared(Player->Movement.Position, Unit->Movement.Position);
        const bool bPreferLiving = Closest && Closest->IsDead() && !Unit->IsDead();
        const bool bCloser = Closest && Closest->IsDead() == Unit->IsDead()
            && (Distance < Best || (Distance == Best && Unit->Guid < Closest->Guid));
        if (!Closest || bPreferLiving || bCloser)
        {
            Closest = Unit;
            Best = Distance;
        }
    }
    return Closest;
}

static int L_FollowUnit(lua_State* L)
{
    const auto* Context = WowLuaApi::GetContext(L);
    auto* Connection = Context ? Context->ConnectionManager : nullptr;
    const auto* Entities = Context ? Context->EntityManager : nullptr;
    const auto* Player = Entities ? Entities->GetLocalPlayer() : nullptr;
    if (!Player || !Connection || Connection->GetState() != EWowSessionState::WorldInGame) return 0;
    const auto Fail = [&](const TCHAR* Key)
    {
        if (Context->EventSystem)
            Context->EventSystem->FireEvent(TEXT("UI_ERROR_MESSAGE"), {Context->EventSystem->ResolveText(Key)});
        return 0;
    };

    const char* RawName = lua_tostring(L, 1);
    const FString Requested = RawName ? UTF8_TO_TCHAR(RawName) : TEXT("");
    FString Name = Requested.IsEmpty() ? TEXT("target") : Requested;
    const FString Realm = Connection->GetRealmName();
    if (!Realm.IsEmpty()) Name.RemoveFromEnd(TEXT("-") + Realm, ESearchCase::IgnoreCase);
    const bool bExact = TargetOptionBool(L, 2);
    const auto* Target = FindNamedUnit(*Context, Name, bExact, [&](const FWowUnitEntity* Unit)
    {
        return Unit->IsPlayer() && !Unit->IsDead() && WowLuaApi::UnitReactionRank(Context, Player, Unit) >= 5;
    });
    if (!Target)
        Target = FindNamedUnit(*Context, Name, bExact, [](const FWowUnitEntity*) { return true; });
    if (!Target)
        return Fail(Name.Equals(TEXT("target"), ESearchCase::IgnoreCase) ? TEXT("ERR_GENERIC_NO_TARGET") : TEXT("ERR_UNIT_NOT_FOUND"));
    if (Target->Guid == Connection->PacketHandler.GetActiveMover()) return 0;
    const auto& Dbc = FDbcStore::Get().ItemUi();
    const auto* SourceFaction = Dbc.ReactionTemplate(Player->GetFactionTemplate());
    const auto* TargetFaction = Dbc.ReactionTemplate(Target->GetFactionTemplate());
    if (!Target->IsPlayer() || Target->GetField64(UnitField::CHARMEDBY)
        || (SourceFaction && TargetFaction && SourceFaction->Group != TargetFaction->Group)
        || WowLuaApi::CanUnitAttack(Context, Player, Target))
        return Fail(TEXT("ERR_INVALID_FOLLOW_TARGET"));

    Connection->FollowUnit.ExecuteIfBound(Target->Guid);
    return 0;
}

static int L_Dismount(lua_State* L)
{
    const auto* Context = WowLuaApi::GetContext(L);
    auto* Connection = Context ? Context->ConnectionManager : nullptr;
    if (Connection && Connection->GetState() == EWowSessionState::WorldInGame)
        Connection->PacketHandler.RequestDismount();
    return 0;
}

static int L_PetAttack(lua_State* L)
{
    const auto* Context = WowLuaApi::GetContext(L);
    auto* Connection = Context ? Context->ConnectionManager : nullptr;
    const auto* Entities = Context ? Context->EntityManager : nullptr;
    const auto* Player = Entities ? Entities->GetLocalPlayer() : nullptr;
    if (!Player || !Connection || !Connection->PacketHandler.HasOrdinaryPetActionBar()) return 0;

    const auto IsAttackable = [&](const FWowUnitEntity* Unit)
    {
        return !Unit->IsDead() && !(Unit->GetField(UnitField::DYNAMIC_FLAGS) & 0x20u) &&
            WowLuaApi::CanUnitAttack(Context, Player, Unit);
    };
    const char* RawName = lua_tostring(L, 1);
    const FString Name = RawName && *RawName ? FString(UTF8_TO_TCHAR(RawName)) : FString(TEXT("target"));
    if (const auto* Unit = FindNamedUnit(*Context, Name, TargetOptionBool(L, 2), IsAttackable))
        Connection->SendPetCommand(WowPetActionType::COMMAND, WowPetCommand::ATTACK, Unit->Guid);
    return 0;
}

static int L_CastPetAction(lua_State* L)
{
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    const int32 SlotIndex = SafePetActionSlot(L);
    if (Ctx && Ctx->ConnectionManager && SlotIndex >= 0)
    {
        auto* Connection = Ctx->ConnectionManager;
        if (Connection->HasCursorPetActionPayload()) Connection->PlacePetActionCursor(SlotIndex);
        else Connection->SendPetActionBarSlot(SlotIndex);
    }
    return 0;
}

static int L_TogglePetAutocast(lua_State* L)
{
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    const int32 SlotIndex = SafePetActionSlot(L);
    if (Ctx && Ctx->ConnectionManager && SlotIndex >= 0)
    {
        Ctx->ConnectionManager->SetPetActionAutocast(SlotIndex);
    }
    return 0;
}

static int L_PickupPetAction(lua_State* L)
{
    const auto* Ctx = WowLuaApi::GetContext(L);
    const int32 SlotIndex = SafePetActionSlot(L);
    if (Ctx && Ctx->ConnectionManager && SlotIndex >= 0) Ctx->ConnectionManager->PickupPetActionCursor(SlotIndex);
    return 0;
}

static FWowActionInvocation ActionAtSlot(lua_State* L, const FWowPacketHandler* Handler)
{
    const auto* Ctx = WowLuaApi::GetContext(L);
    return Handler && Ctx && Ctx->ConnectionManager
        ? UWowConnectionManager::ResolveActionInvocation(Ctx->ConnectionManager->GetActionSlotData(SafeActionSlot(L)), 0)
        : FWowActionInvocation{};
}

static const FWowPacketHandler* ActionHandler(lua_State* L)
{
    const auto* Context = WowLuaApi::GetContext(L);
    return Context && Context->ConnectionManager ? &Context->ConnectionManager->PacketHandler : nullptr;
}

static int L_IsCurrentAction(lua_State* L)
{
    const auto* Handler = ActionHandler(L);
    const auto Action=ActionAtSlot(L,Handler);
    lua_pushboolean(L,Handler && ((Action.Kind==EWowActionInvocationKind::AutoAttack && Handler->LocalMeleeAttacking)
        || (Action.Kind==EWowActionInvocationKind::SpellCast && Handler->IsLocalCurrentSpell(Action.ActionId))));
    return 1;
}

static int L_IsAutoRepeatAction(lua_State* L)
{
    const auto* Handler = ActionHandler(L);
    const FWowActionInvocation Action = ActionAtSlot(L, Handler);
    lua_pushboolean(L, Handler && Action.Kind == EWowActionInvocationKind::SpellCast && Action.ActionId == Handler->LocalAutoRepeatSpell);
    return 1;
}

static int L_IsUsableAction(lua_State* L)
{
    // IsUsableAction(slot) → usable, noMana
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    int32 Slot = SafeActionSlot(L);

    if (Ctx && Ctx->ConnectionManager && Slot >= 0 && Slot < 144)
    {
        if (const auto* Action = VehicleActionAt(Ctx->ConnectionManager, Slot))
        {
            auto& Handler = Ctx->ConnectionManager->PacketHandler;
            const auto* Caster = Handler.EntityManager.FindUnit(Handler.PetActionBar.PetGuid);
            const bool bNoPower = Caster && !Handler.HasSpellPower(*Caster, Action->ActionId);
            lua_pushboolean(L, Caster && !bNoPower);
            lua_pushboolean(L, bNoPower);
            return 2;
        }
        if (const uint32 ActionData = Ctx->ConnectionManager->GetActionSlotData(Slot))
        {
            uint8 ActionType = (ActionData >> 24) & 0xFF;
            uint32 ActionId = ActionData & 0x00FFFFFF;

            if (ActionType == FWowEquipmentSet::ActionType)
            {
                const auto& Handler = Ctx->ConnectionManager->PacketHandler;
                lua_getglobal(L, "CanUseEquipmentSets");
                lua_call(L, 0, 1);
                const bool bUsable = lua_tointeger(L, -1) != 0 && Handler.FindEquipmentSet(ActionId);
                lua_pop(L, 1);
                lua_pushboolean(L, bUsable);
                lua_pushboolean(L, 0);
                return 2;
            }
            if (ActionType == 0) // Spell
            {
                // Check if player knows the spell
                const FWowPacketHandler& Handler = Ctx->ConnectionManager->PacketHandler;
                if (Handler.KnownSpells.Contains(ActionId))
                {
                    const auto* Player = Ctx->EntityManager ? Ctx->EntityManager->GetLocalPlayer() : nullptr;
                    const bool bNoPower = Player && !Handler.HasSpellPower(*Player, ActionId);
                    lua_pushboolean(L, !bNoPower);
                    lua_pushboolean(L, bNoPower);
                    return 2;
                }
            }
        }
    }

    lua_pushboolean(L, 1);
    lua_pushboolean(L, 0);
    return 2;
}

static int L_IsAttackAction(lua_State* L)
{
    lua_pushboolean(L, ActionAtSlot(L, ActionHandler(L)).Kind == EWowActionInvocationKind::AutoAttack);
    return 1;
}

static int L_GetBonusBarOffset(lua_State* L)
{
    if (const auto* Context=WowLuaApi::GetContext(L); Context && Context->ConnectionManager)
    {
        lua_pushnumber(L,Context->ConnectionManager->GetBonusActionOffset()); return 1;
    }
    const auto* Ctx = WowLuaApi::GetContext(L);
    const auto* Player = Ctx && Ctx->EntityManager ? Ctx->EntityManager->GetLocalPlayer() : nullptr;
    const uint8 Form = Player ? Player->GetFieldByte(UnitField::BYTES_2, 3) : 0;
    int32 Offset = 0;
    switch (Form)
    {
    case 1: case 17: Offset = 1; break; // Cat / battle stance
    case 18: Offset = 2; break; // Defensive stance
    case 5: case 8: case 19: Offset = 3; break; // Bear / dire bear / berserker
    case 31: Offset = 4; break; // Moonkin
    default: break;
    }
    lua_pushnumber(L, Offset);
    return 1;
}

static int L_GetCurrentActionBarPage(lua_State* L)
{
    const auto* Context = WowLuaApi::GetContext(L);
    const auto* Connection = Context ? Context->ConnectionManager : nullptr;
    lua_pushinteger(L, Connection ? Connection->GetActionBarPage() : Context ? Context->OfflineActionBarPage : 1);
    return 1;
}

static int L_ChangeActionBarPage(lua_State* L)
{
    constexpr int32 PageCount = UWowConnectionManager::ActionBarPageCount;
    const double Requested = lua_tonumber(L, 1);
    if (!(Requested >= 1 && Requested < PageCount + 1.0))
        return luaL_error(L, "ChangeActionBarPage() needs a page in the range 1 to %d", PageCount);

    auto* Context = WowLuaApi::GetContext(L);
    if (!Context) return 0;
    const int32 Page = static_cast<int32>(Requested);
    const bool bChanged = Context->ConnectionManager ? Context->ConnectionManager->ChangeActionBarPage(Page)
        : Context->OfflineActionBarPage != Page;
    if (!Context->ConnectionManager) Context->OfflineActionBarPage = Page;
    if (bChanged && Context->EventSystem) Context->EventSystem->FireEvent(TEXT("ACTIONBAR_PAGE_CHANGED"));
    return 0;
}

// ─── Spell functions ────────────────────────────────────────────────────────────
static int L_GetSpellCooldown(lua_State* L)
{
    return WowLuaApi::PushSpellCooldown(L, static_cast<uint32>(luaL_checknumber(L, 1)), true);
}

static int L_CastSpellByID(lua_State* L)
{
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    if (!Ctx || !Ctx->ConnectionManager) return 0;

    int32 SpellId = static_cast<int32>(luaL_checknumber(L, 1));
    int64 TargetGuid = Ctx->ConnectionManager->GetTargetGuid();
    Ctx->ConnectionManager->SendCastSpell(SpellId, TargetGuid);
    return 0;
}

static int L_CastSpellByName(lua_State* L)
{
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    if (!Ctx || !Ctx->ConnectionManager) return 0;

    const char* SpellName = luaL_checkstring(L, 1);
    FString NameStr = UTF8_TO_TCHAR(SpellName);

    // Strip rank suffix like "Fireball(Rank 1)" — WoW API convention
    int32 ParenIdx = INDEX_NONE;
    if (NameStr.FindChar(TEXT('('), ParenIdx))
    {
        NameStr.LeftInline(ParenIdx);
        NameStr.TrimEndInline();
    }

    // Look up spell ID from DBC by name, matching against known spells
    const FSpellDbc& Spells = FDbcStore::Get().Spells();
    const FWowPacketHandler& Handler = Ctx->ConnectionManager->PacketHandler;
    uint32 FoundSpellId = 0;

    for (const FSpellDbcEntry& Entry : Spells.GetAll())
    {
        if (Entry.SpellName.Equals(NameStr, ESearchCase::IgnoreCase) && Handler.KnownSpells.Contains(Entry.ID))
        {
            // Pick the highest-rank known spell with this name
            FoundSpellId = Entry.ID;
        }
    }

    if (FoundSpellId != 0)
    {
        int64 TargetGuid = Ctx->ConnectionManager->GetTargetGuid();
        if(lua_isstring(L,2))
        {
            const auto* Target=WowLuaApi::ResolveUnitToken(L,2);
            if(!Target) return 0;
            TargetGuid=Target->Guid;
        }
        Ctx->ConnectionManager->SendCastSpell(FoundSpellId, TargetGuid);
    }

    return 0;
}

static int L_GetSpellTexture(lua_State* L)
{
    // GetSpellTexture(spellId) → texture
    int32 SpellId = static_cast<int32>(luaL_checknumber(L, 1));
    const FSpellDbcEntry* SpellEntry = FDbcStore::Get().Spells().GetById(SpellId);
    if (SpellEntry)
    {
        const FSpellIconDbcEntry* IconEntry = FDbcStore::Get().SpellIcons().GetById(SpellEntry->SpellIconID);
        if (IconEntry)
        {
            lua_pushstring(L, TCHAR_TO_UTF8(*IconEntry->TexturePath));
            return 1;
        }
    }
    lua_pushstring(L, "Interface\\Icons\\INV_Misc_QuestionMark");
    return 1;
}

static int L_GetNumSpellTabs(lua_State* L)
{
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    if (Ctx && Ctx->EntityManager)
    {
        FWowPlayerEntity* Player = Ctx->EntityManager->GetLocalPlayer();
        if (Player)
        {
            uint8 ClassId = Player->GetClassId();
            // Each class has different talent tabs, but spell books typically have 2-4 tabs
            // For simplicity, return 3 for most classes
            lua_pushnumber(L, 3);
            return 1;
        }
    }
    lua_pushnumber(L, 3);
    return 1;
}

static int L_GetSpellTabInfo(lua_State* L)
{
    // GetSpellTabInfo(index) → name, texture, offset, numSpells
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    int32 TabIndex = static_cast<int32>(luaL_checknumber(L, 1));

    if (Ctx && Ctx->EntityManager)
    {
        FWowPlayerEntity* Player = Ctx->EntityManager->GetLocalPlayer();
        if (Player)
        {
            uint8 ClassId = Player->GetClassId();

            // Get talent tabs for this class from TalentTab DBC
            const FTalentTabDbc& TalentTabs = FDbcStore::Get().TalentTabs();
            int32 TabCount = 0;
            for (const FTalentTabDbcEntry& TabEntry : TalentTabs.GetAll())
            {
                uint32 ClassMask = 1u << (ClassId - 1);
                if ((TabEntry.ClassMask & ClassMask) != 0)
                {
                    if (TabCount == TabIndex - 1) // Convert 1-based to 0-based
                    {
                        lua_pushstring(L, TCHAR_TO_UTF8(*TabEntry.Name)); // name
                        FString TexturePath = FString::Printf(TEXT("Interface\\Icons\\Spell_Icon_%d"), TabEntry.SpellIcon);
                        lua_pushstring(L, TCHAR_TO_UTF8(*TexturePath)); // texture
                        lua_pushnumber(L, TabCount * 12); // offset (approximate)
                        lua_pushnumber(L, 12); // numSpells (approximate)
                        return 4;
                    }
                    TabCount++;
                }
            }
        }
    }

    // Fallback for unknown tabs
    const char* TabNames[] = { "General", "Shadow", "Holy" };
    const char* TabTextures[] = { "Interface\\Icons\\Spell_Holy_MagicalSentry",
                                  "Interface\\Icons\\Spell_Shadow_ShadowWordPain",
                                  "Interface\\Icons\\Spell_Holy_HolyBolt" };

    if (TabIndex >= 1 && TabIndex <= 3)
    {
        lua_pushstring(L, TabNames[TabIndex - 1]); // name
        lua_pushstring(L, TabTextures[TabIndex - 1]); // texture
        lua_pushnumber(L, (TabIndex - 1) * 12); // offset
        lua_pushnumber(L, 12); // numSpells
        return 4;
    }

    lua_pushstring(L, "");
    lua_pushstring(L, "");
    lua_pushnumber(L, 0);
    lua_pushnumber(L, 0);
    return 4;
}

static int PushSpellRange(lua_State* L,uint32 SpellId,const FWowEntity* Target,const FWowEntity* Caster=nullptr,
    bool AllowGameObject=false)
{
    const auto* Ctx=WowLuaApi::GetContext(L);
    const auto* Player=Caster?Caster:Ctx && Ctx->EntityManager?Ctx->EntityManager->GetLocalPlayer():nullptr;
    const auto* Spell=FDbcStore::Get().Spells().GetById(SpellId);
    const auto* Range=Spell?FDbcStore::Get().Spells().GetRange(Spell->RangeIndex):nullptr;
    if (!Player || !Target || (!Target->IsUnit() && !(AllowGameObject && Target->IsGameObject())) || !Range)
    {
        lua_pushnil(L);
        return 1;
    }
    const bool Friendly=GetUnitRelationship(Ctx,Player,Target)==EWowUnitRelationship::Friendly;
    const float Distance=FVector::Distance(Player->Movement.Position,Target->Movement.Position);
    const float CasterReach=FMath::Max(0.f,Player->GetFieldFloat(UnitField::COMBATREACH));
    const float Reach=CasterReach+(Target->IsUnit()?FMath::Max(0.f,Target->GetFieldFloat(UnitField::COMBATREACH)):CasterReach);
    const float Melee=FMath::Max(5.f,Reach+4.f/3.f);
    const float RangeReach=Target->IsUnit()?Reach:0.f;
    float Minimum=Range->Min[Friendly?1:0], Maximum=Range->Max[Friendly?1:0];
    if (SpellId==6603 || Range->Flags==1) Maximum=Melee;
    else
    {
        Maximum+=RangeReach;
        if (Range->Flags==2) Minimum+=Melee;
        else if (Minimum>0) Minimum+=RangeReach;
    }
    const bool InRange=Target==Player || (Distance>=Minimum && Distance<=Maximum);
    lua_pushnumber(L,InRange?1:0);
    return 1;
}

static FWowEntity* ResolveRangeTarget(lua_State* L,int32 Index)
{
    if (!lua_isnoneornil(L,Index)) return ResolveUnit(L,Index);
    const auto* Context=WowLuaApi::GetContext(L);
    return Context && Context->EntityManager && Context->ConnectionManager
        ? Context->EntityManager->Find(Context->ConnectionManager->GetTargetGuid()) : nullptr;
}

static const FWowEntity* FindSelectedActionRangeTarget(const FWowEntity* Target, const FSpellDbcEntry& Spell,
    const FWowLuaContext& Context, const FWowEntity& Player)
{
    enum : uint32
    {
        Unit = 0x2,
        Party = 0x4,
        Raid = 0x8,
        Enemy = 0x80,
        Ally = 0x100,
        EnemyCorpse = 0x200,
        Dead = 0x400,
        GameObject = 0x800,
        GameObjectOrItem = 0x4000,
        AllyCorpse = 0x8000,
    };

    if (!Target) return nullptr;

    // Explicit masks and selected-target effects determine whether a range check applies.
    uint32 Mask = Spell.Targets & 0xffff;
    bool TargetsPet = false;
    for (const uint32 ImplicitTarget : Spell.EffectImplicitTargetA)
    {
        switch (ImplicitTarget)
        {
        case 1: Mask &= ~Dead; break;
        case 5: Mask &= ~AllyCorpse; TargetsPet = true; break;
        case 6: case 53: Mask |= Enemy; break;
        case 21: case 45: Mask |= Ally; break;
        case 23: Mask |= GameObject; break;
        case 25: case 63: case 64: case 65: case 66: case 67: case 68: case 69: case 70: case 71: case 74: case 75:
            Mask |= Unit;
            break;
        case 26: Mask |= GameObjectOrItem; break;
        case 35: Mask |= Raid; break;
        case 57: case 61: Mask |= Party; break;
        }
    }
    if (TargetsPet && !(Mask & Unit))
    {
        Target = Context.EntityManager->Find(ResolveUnitGuidToken(&Context, TEXT("pet")));
        Mask |= Unit;
    }
    if (!Target) return nullptr;
    if (Target->IsGameObject()) return Mask & (GameObject | GameObjectOrItem) ? Target : nullptr;
    if (!Target->IsUnit()) return nullptr;

    const uint32 Flags = Target->GetField(UnitField::FLAGS);
    const bool Alive = Target->GetField(UnitField::HEALTH) > 0;
    const bool Feigned = (Target->GetField(UnitField::DYNAMIC_FLAGS) & 0x20) != 0;
    const uint32 CreatureType = Target->IsPlayer() ? 7 : Context.ConnectionManager
        ? Context.ConnectionManager->PacketHandler.CreatureTypes.FindRef(Target->Entry) : 0;
    const bool CreatureAllowed = !Spell.TargetCreatureType || (CreatureType >= 1 && CreatureType <= 32
        && (Spell.TargetCreatureType & (1u << (CreatureType - 1))));
    const bool LifeStateAllowed = Alive ? !(Mask & Dead)
        : Feigned || (Mask & (Dead | EnemyCorpse | AllyCorpse)) || (Spell.AttributesEx2 & 1);
    if (!CreatureAllowed || !LifeStateAllowed || ((Flags & 0x10000) && !(Spell.AttributesEx6 & 0x1000000)))
        return nullptr;

    if ((Mask & Unit) && !(Flags & 0x100)) return Target;
    if ((Mask & Enemy) && WowLuaApi::CanUnitAttack(&Context, &Player, Target)) return Target;
    const bool Friendly = GetUnitRelationship(&Context, &Player, Target) == EWowUnitRelationship::Friendly;
    if (Friendly && (Mask & Ally)) return Target;
    if (Friendly && (Mask & (Party | Raid)))
    {
        const uint64 OwnerGuid = ResolveControllingGuid(Target);
        if (OwnerGuid == Player.Guid) return Target;
        if (Context.ConnectionManager)
        {
            const auto& Group = Context.ConnectionManager->PacketHandler.GroupInfo;
            const auto* Member = Group.FindMember(OwnerGuid);
            if (Member && ((Mask & Raid) || Member->Group == Group.SelfSubgroup)) return Target;
        }
    }
    if (!Alive && (Mask & AllyCorpse) && Friendly && (Target->IsPlayer() || Target->GetField(UnitField::PETNUMBER))) return Target;
    if (!Alive && (Mask & EnemyCorpse) && !Friendly && Target->IsPlayer()) return Target;
    return nullptr;
}

static int PushSelectedActionRange(lua_State* L, uint32 SpellId, uint64 TargetGuid)
{
    const auto* Context = WowLuaApi::GetContext(L);
    const auto* Player = Context && Context->EntityManager ? Context->EntityManager->GetLocalPlayer() : nullptr;
    const auto* Spell = FDbcStore::Get().Spells().GetById(SpellId);
    const auto* Target = Player && Spell ? FindSelectedActionRangeTarget(
        Context->EntityManager->Find(TargetGuid), *Spell, *Context, *Player) : nullptr;
    return PushSpellRange(L, SpellId, Target, Player, true);
}

int WowLuaApi::PushItemUseRange(lua_State* L, uint32 SpellId, int32 TargetArgument)
{
    const auto* Context = GetContext(L);
    const char* Token = lua_tostring(L, TargetArgument);
    const uint64 TargetGuid = Token && *Token ? ResolveUnitGuidToken(Context, UTF8_TO_TCHAR(Token))
        : Context && Context->ConnectionManager ? Context->ConnectionManager->GetTargetGuid() : 0;
    return PushSelectedActionRange(L, SpellId, TargetGuid);
}

static uint32 ActionItemUseSpell(const FWowPacketHandler& Handler, uint32 ItemId)
{
    const auto* Item = Handler.ItemTemplates.Find(ItemId);
    return Item ? Item->UseSpellId : 0;
}

static uint64 ResolveActionRangeGuid(lua_State* L, int32 UnitArg, int32 MacroUnitArg,
    const UWowConnectionManager& Connection)
{
    uint64 Guid = lua_isstring(L, UnitArg) ? ResolveUnitGuid(L, UnitArg) : 0;
    if (!Guid && MacroUnitArg && lua_isstring(L, MacroUnitArg)) Guid = ResolveUnitGuid(L, MacroUnitArg);
    return Guid ? Guid : Connection.GetTargetGuid();
}

static int L_MacroActionInRange(lua_State* L)
{
    const auto* Context = WowLuaApi::GetContext(L);
    if (!Context || !Context->ConnectionManager) { lua_pushnil(L); return 1; }
    const auto* Connection = Context->ConnectionManager;
    const uint32 ItemId = uint32(lua_tointeger(L, 2));
    const uint32 SpellId = ItemId ? ActionItemUseSpell(Connection->PacketHandler, ItemId)
        : uint32(lua_tointeger(L, 1));

    return PushSelectedActionRange(L, SpellId, ResolveActionRangeGuid(L, 3, 4, *Connection));
}

static int L_IsActionInRange(lua_State* L)
{
    auto* Ctx=WowLuaApi::GetContext(L);
    const int32 Slot=SafeActionSlot(L);
    if (!Ctx || !Ctx->ConnectionManager) { lua_pushnil(L); return 1; }
    auto& Handler = Ctx->ConnectionManager->PacketHandler;
    if (const auto* Vehicle = VehicleActionAt(Ctx->ConnectionManager, Slot))
        return PushSpellRange(L, Vehicle->ActionId, ResolveRangeTarget(L, 2), Handler.EntityManager.FindUnit(Handler.PetActionBar.PetGuid));
    const uint32 Action=Ctx->ConnectionManager->GetActionSlotData(Slot);
    if ((Action >> 24) == 128)
        return PushSelectedActionRange(L, ActionItemUseSpell(Handler, Action & 0x00ffffff),
            ResolveActionRangeGuid(L, 2, 0, *Ctx->ConnectionManager));
    if (!Action || (Action>>24)!=0) { lua_pushnil(L); return 1; }
    return PushSpellRange(L,Action&0x00ffffff,ResolveRangeTarget(L,2));
}

static int L_IsSpellInRange(lua_State* L)
{
    auto* Ctx=WowLuaApi::GetContext(L);
    uint32 SpellId=0; int32 UnitArg=2;
    if (lua_isnumber(L,1))
    {
        if (lua_gettop(L)>=3) { ResolveSpellBookSpellId(L,lua_tointeger(L,1),luaL_optstring(L,2,"spell"),SpellId); UnitArg=3; }
        else SpellId=lua_tointeger(L,1);
    }
    else if (Ctx && Ctx->ConnectionManager)
    {
        const FString Name=UTF8_TO_TCHAR(luaL_checkstring(L,1));
        for (const uint32 Id : Ctx->ConnectionManager->PacketHandler.KnownSpells)
            if (const auto* Spell=FDbcStore::Get().Spells().GetById(Id); Spell && Spell->SpellName==Name) { SpellId=Id; break; }
    }
    return PushSpellRange(L,SpellId,ResolveRangeTarget(L,UnitArg));
}

static int L_GetSpellBookItemInfo(lua_State* L)
{
    // GetSpellBookItemInfo(index, bookType) → spellType, spellId
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    int32 Index = static_cast<int32>(luaL_checknumber(L, 1));
    const char* BookType = luaL_optstring(L, 2, "spell");

    if (Ctx && Ctx->ConnectionManager && strcmp(BookType, "spell") == 0)
    {
        const TSet<uint32>& KnownSpells = Ctx->ConnectionManager->PacketHandler.KnownSpells;

        if (Index > 0 && Index <= KnownSpells.Num())
        {
            // Convert set to array for indexing
            TArray<uint32> SpellArray = KnownSpells.Array();
            SpellArray.Sort();

            if (Index - 1 < SpellArray.Num())
            {
                uint32 SpellId = SpellArray[Index - 1];
                lua_pushstring(L, "SPELL"); // spellType
                lua_pushnumber(L, SpellId); // spellId
                return 2;
            }
        }
    }

    lua_pushstring(L, "SPELL");
    lua_pushnumber(L, 0);
    return 2;
}

// ─── Item stubs ─────────────────────────────────────────────────────────────────
static int L_GetItemInfo(lua_State* L)
{
    // GetItemInfo(itemId) → name, link, quality, iLevel, reqLevel, class, subclass, maxStack, equipSlot, texture, vendorPrice
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    uint32 ItemId = static_cast<uint32>(luaL_checknumber(L, 1));

    // For now, check if we have cached item data from inventory/server
    if (Ctx && Ctx->ConnectionManager)
    {
        // TODO: Check if item data is cached from server packets or inventory
        // For now, return improved defaults based on common items

        // Check for well-known item ranges
        if (ItemId >= 6948 && ItemId <= 6948) // Hearthstone
        {
            lua_pushstring(L, "Hearthstone");
            lua_pushnil(L);
            lua_pushnumber(L, 1); // Poor quality (white)
            lua_pushnumber(L, 1);
            lua_pushnumber(L, 1);
            lua_pushstring(L, "Miscellaneous");
            lua_pushstring(L, "");
            lua_pushnumber(L, 1);
            lua_pushstring(L, "");
            lua_pushstring(L, "Interface\\Icons\\INV_Misc_Rune_01");
            lua_pushnumber(L, 0);
            return 11;
        }
        else if (ItemId >= 2447 && ItemId <= 2447) // Peacebloom
        {
            lua_pushstring(L, "Peacebloom");
            lua_pushnil(L);
            lua_pushnumber(L, 1); // Poor quality
            lua_pushnumber(L, 1);
            lua_pushnumber(L, 1);
            lua_pushstring(L, "Trade Goods");
            lua_pushstring(L, "Herb");
            lua_pushnumber(L, 20);
            lua_pushstring(L, "");
            lua_pushstring(L, "Interface\\Icons\\INV_Misc_Flower_02");
            lua_pushnumber(L, 125);
            return 11;
        }
    }

    // Default fallback for unknown items
    lua_pushstring(L, "Unknown Item"); // name
    lua_pushnil(L); // link
    lua_pushnumber(L, 1); // quality
    lua_pushnumber(L, 1); // iLevel
    lua_pushnumber(L, 1); // reqLevel
    lua_pushstring(L, "Miscellaneous"); // class
    lua_pushstring(L, ""); // subclass
    lua_pushnumber(L, 1); // maxStack
    lua_pushstring(L, ""); // equipSlot
    lua_pushstring(L, "Interface\\Icons\\INV_Misc_QuestionMark"); // texture
    lua_pushnumber(L, 0); // vendorPrice
    return 11;
}

static FString BuildItemLink(uint32 ItemEntry)
{
    return FString::Printf(TEXT("|cffffffff|Hitem:%u:0:0:0:0:0:0:0:0|h[Item %u]|h|r"), ItemEntry, ItemEntry);
}

static int32 NormalizeEquipmentInventorySlot(int32 SlotId)
{
    return (SlotId >= 1 && SlotId <= 19) ? (SlotId - 1) : INDEX_NONE;
}

static bool ResolveContainerItem(FWowLuaContext* Ctx, int32 BagId, int32 SlotId, uint64& OutItemGuid, FWowItemEntity*& OutItem)
{
    OutItemGuid = 0;
    OutItem = nullptr;

    if (!Ctx || !Ctx->EntityManager)
    {
        return false;
    }

    FWowPlayerEntity* Player = Ctx->EntityManager->GetLocalPlayer();
    if (!Player || SlotId <= 0)
    {
        return false;
    }

    if (BagId == 0)
    {
        OutItemGuid = Player->GetBackpackItemGuid(static_cast<uint8>(SlotId - 1));
    }
    else if (BagId >= 1 && BagId <= 4)
    {
        const uint64 BagGuid = Player->GetBagGuid(static_cast<uint8>(BagId));
        if (BagGuid != 0)
        {
            if (FWowContainerEntity* Container = Ctx->EntityManager->FindContainer(BagGuid))
            {
                OutItemGuid = Container->GetItemGuidAtSlot(SlotId - 1);
            }
        }
    }

    if (OutItemGuid == 0)
    {
        return false;
    }

    OutItem = Ctx->EntityManager->FindItem(OutItemGuid);
    return OutItem != nullptr;
}

static bool ResolveInventoryItem(FWowLuaContext* Ctx, int32 SlotId, uint64& OutItemGuid, FWowItemEntity*& OutItem)
{
    OutItemGuid = 0;
    OutItem = nullptr;

    if (!Ctx || !Ctx->EntityManager)
    {
        return false;
    }

    const int32 EquipmentSlot = NormalizeEquipmentInventorySlot(SlotId);
    if (EquipmentSlot == INDEX_NONE)
    {
        return false;
    }

    FWowPlayerEntity* Player = Ctx->EntityManager->GetLocalPlayer();
    if (!Player)
    {
        return false;
    }

    OutItemGuid = Player->GetEquipmentItemGuid(static_cast<uint8>(EquipmentSlot));
    if (OutItemGuid == 0)
    {
        return false;
    }

    OutItem = Ctx->EntityManager->FindItem(OutItemGuid);
    return OutItem != nullptr;
}

static int L_GetContainerItemInfo(lua_State* L)
{
    // GetContainerItemInfo(bag, slot) → texture, count, locked, quality, readable, lootable, link
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    int32 BagId = static_cast<int32>(luaL_checknumber(L, 1));
    int32 SlotId = static_cast<int32>(luaL_checknumber(L, 2));

    uint64 ItemGuid = 0;
    FWowItemEntity* Item = nullptr;
    if (ResolveContainerItem(Ctx, BagId, SlotId, ItemGuid, Item))
    {
        const FString IconPath = FString::Printf(TEXT("Interface\\Icons\\INV_Misc_Item_%d"), Item->Entry);
        const FString ItemLink = BuildItemLink(Item->Entry);
        lua_pushstring(L, TCHAR_TO_UTF8(*IconPath)); // texture
        lua_pushnumber(L, Item->GetStackCount()); // count
        lua_pushboolean(L, 0); // locked
        lua_pushnumber(L, 1); // quality (would need item DBC lookup)
        lua_pushboolean(L, 0); // readable
        lua_pushboolean(L, 0); // lootable
        lua_pushstring(L, TCHAR_TO_UTF8(*ItemLink)); // link
        return 7;
    }

    lua_pushnil(L); // texture
    lua_pushnumber(L, 0); // count
    lua_pushboolean(L, 0); // locked
    lua_pushnumber(L, 1); // quality
    lua_pushboolean(L, 0); // readable
    lua_pushboolean(L, 0); // lootable
    lua_pushnil(L); // link
    return 7;
}

static int L_GetContainerNumSlots(lua_State* L)
{
    int32 BagId = static_cast<int32>(luaL_checknumber(L, 1));

    if (BagId == 0) // Backpack
    {
        lua_pushnumber(L, 16); // Standard backpack size
        return 1;
    }

    // For other bags, check if they exist and get their slot count
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    if (Ctx && Ctx->EntityManager)
    {
        FWowPlayerEntity* Player = Ctx->EntityManager->GetLocalPlayer();
        if (Player && BagId >= 1 && BagId <= 4)
        {
            uint64 BagGuid = Player->GetBagGuid(static_cast<uint8>(BagId));
            if (BagGuid != 0)
            {
                FWowContainerEntity* Container = Ctx->EntityManager->FindContainer(BagGuid);
                if (Container)
                {
                    lua_pushnumber(L, Container->GetNumSlots());
                    return 1;
                }
            }
        }
    }

    lua_pushnumber(L, 0);
    return 1;
}

static int L_GetBagName(lua_State* L)
{
    int32 BagId = static_cast<int32>(luaL_checknumber(L, 1));
    if (BagId == 0)
    {
        lua_pushstring(L, "Backpack");
        return 1;
    }

    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    if (Ctx && Ctx->EntityManager)
    {
        FWowPlayerEntity* Player = Ctx->EntityManager->GetLocalPlayer();
        if (Player && BagId >= 1 && BagId <= 4)
        {
            const uint64 BagGuid = Player->GetBagGuid(static_cast<uint8>(BagId));
            if (BagGuid != 0)
            {
                lua_pushstring(L, "Bag");
                return 1;
            }
        }
    }

    lua_pushnil(L);
    return 1;
}

static int L_GetContainerItemLink(lua_State* L)
{
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    int32 BagId = static_cast<int32>(luaL_checknumber(L, 1));
    int32 SlotId = static_cast<int32>(luaL_checknumber(L, 2));

    uint64 ItemGuid = 0;
    FWowItemEntity* Item = nullptr;
    if (ResolveContainerItem(Ctx, BagId, SlotId, ItemGuid, Item))
    {
        const FString ItemLink = BuildItemLink(Item->Entry);
        lua_pushstring(L, TCHAR_TO_UTF8(*ItemLink));
        return 1;
    }

    lua_pushnil(L);
    return 1;
}

static int L_GetContainerFreeSlots(lua_State* L)
{
    // GetContainerFreeSlots(bag) → freeSlots, bagFamily
    lua_pushnumber(L, 0);
    lua_pushnumber(L, 0);
    return 2;
}

static int L_GetInventoryItemLink(lua_State* L)
{
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    int32 ArgIndex = 1;
    if (lua_gettop(L) >= 2 && lua_isstring(L, 1))
    {
        const FString UnitId = UTF8_TO_TCHAR(lua_tostring(L, 1));
        if (UnitId != TEXT("player"))
        {
            lua_pushnil(L);
            return 1;
        }
        ArgIndex = 2;
    }

    int32 SlotId = static_cast<int32>(luaL_checknumber(L, ArgIndex));

    uint64 ItemGuid = 0;
    FWowItemEntity* Item = nullptr;
    if (ResolveInventoryItem(Ctx, SlotId, ItemGuid, Item))
    {
        const FString ItemLink = BuildItemLink(Item->Entry);
        lua_pushstring(L, TCHAR_TO_UTF8(*ItemLink));
        return 1;
    }

    lua_pushnil(L);
    return 1;
}

static int L_GetInventoryItemTexture(lua_State* L)
{
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    int32 ArgIndex = 1;
    if (lua_gettop(L) >= 2 && lua_isstring(L, 1))
    {
        const FString UnitId = UTF8_TO_TCHAR(lua_tostring(L, 1));
        if (UnitId != TEXT("player"))
        {
            lua_pushnil(L);
            return 1;
        }
        ArgIndex = 2;
    }

    int32 SlotId = static_cast<int32>(luaL_checknumber(L, ArgIndex));

    uint64 ItemGuid = 0;
    FWowItemEntity* Item = nullptr;
    if (ResolveInventoryItem(Ctx, SlotId, ItemGuid, Item))
    {
        // TODO: Look up item texture from ItemDisplayInfo DBC
        // For now, return a generic texture based on the WoW slot id (1-19).
        const char* SlotTextures[] = {
            "Interface\\Icons\\INV_Helmet_02", // Head
            "Interface\\Icons\\INV_Jewelry_Necklace_03", // Neck
            "Interface\\Icons\\INV_Shoulder_05", // Shoulder
            "Interface\\Icons\\INV_Shirt_02", // Shirt
            "Interface\\Icons\\INV_Chest_Leather_01", // Chest
            "Interface\\Icons\\INV_Belt_05", // Waist
            "Interface\\Icons\\INV_Pants_03", // Legs
            "Interface\\Icons\\INV_Boots_08", // Feet
            "Interface\\Icons\\INV_Bracer_03", // Wrist
            "Interface\\Icons\\INV_Gauntlets_05", // Hands
            "Interface\\Icons\\INV_Jewelry_Ring_03", // Finger1
            "Interface\\Icons\\INV_Jewelry_Ring_02", // Finger2
            "Interface\\Icons\\INV_Jewelry_Talisman_01", // Trinket1
            "Interface\\Icons\\INV_Jewelry_Talisman_02", // Trinket2
            "Interface\\Icons\\INV_Misc_Cape_01", // Back
            "Interface\\Icons\\INV_Weapon_Rifle_01", // Main Hand
            "Interface\\Icons\\INV_Shield_05", // Off Hand
            "Interface\\Icons\\INV_Weapon_Bow_01", // Ranged
            "Interface\\Icons\\INV_Misc_Tabard_01" // Tabard
        };

        const int32 EquipmentSlot = NormalizeEquipmentInventorySlot(SlotId);
        if (EquipmentSlot != INDEX_NONE && EquipmentSlot < UE_ARRAY_COUNT(SlotTextures))
        {
            lua_pushstring(L, SlotTextures[EquipmentSlot]);
            return 1;
        }
    }

    lua_pushnil(L);
    return 1;
}

static uint8 NormalizeDestinationBagId(int32 BagIdOrInventorySlot)
{
    if (BagIdOrInventorySlot <= 0)
    {
        return 255;
    }

    if (BagIdOrInventorySlot >= 1 && BagIdOrInventorySlot <= 4)
    {
        return static_cast<uint8>(BagIdOrInventorySlot);
    }

    if (BagIdOrInventorySlot >= 20 && BagIdOrInventorySlot <= 23)
    {
        return static_cast<uint8>(BagIdOrInventorySlot - 19);
    }

    return 255;
}

static int L_PickupContainerItem(lua_State* L)
{
    const int32 Bag = static_cast<int32>(luaL_checknumber(L, 1));
    const int32 Slot = static_cast<int32>(luaL_checknumber(L, 2));
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    if (!Ctx || !Ctx->ConnectionManager)
    {
        return 0;
    }

    if (Ctx->ConnectionManager->HasCursorItemPayload())
    {
        Ctx->ConnectionManager->PlaceCursorIntoContainerSlot(
            NormalizeDestinationBagId(Bag),
            static_cast<uint8>(FMath::Max(Slot - 1, 0)));
        return 0;
    }

    uint64 ItemGuid = 0;
    FWowItemEntity* Item = nullptr;
    if (ResolveContainerItem(Ctx, Bag, Slot, ItemGuid, Item))
    {
        Ctx->ConnectionManager->PickupBagItemCursor(
            static_cast<uint8>(Bag == 0 ? 255 : Bag),
            static_cast<uint8>(Slot - 1),
            static_cast<int32>(Item->Entry),
            BuildItemLink(Item->Entry));
    }

    return 0;
}

static int L_UseContainerItem(lua_State* L)
{
    const int32 Bag = static_cast<int32>(luaL_checknumber(L, 1));
    const int32 Slot = static_cast<int32>(luaL_checknumber(L, 2));
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    if (Ctx && Ctx->ConnectionManager)
    {
        Ctx->ConnectionManager->SendAutoEquipItem(
            static_cast<uint8>(Bag == 0 ? 255 : Bag),
            static_cast<uint8>(FMath::Max(Slot - 1, 0)));
    }
    return 0;
}

static int L_PickupInventoryItem(lua_State* L)
{
    const int32 InventorySlot = static_cast<int32>(luaL_checknumber(L, 1));
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    if (!Ctx || !Ctx->ConnectionManager)
    {
        return 0;
    }

    if (Ctx->ConnectionManager->HasCursorItemPayload())
    {
        Ctx->ConnectionManager->AutoEquipCursorItem();
        return 0;
    }

    uint64 ItemGuid = 0;
    FWowItemEntity* Item = nullptr;
    if (ResolveInventoryItem(Ctx, InventorySlot, ItemGuid, Item))
    {
        const int32 EquipmentSlot = NormalizeEquipmentInventorySlot(InventorySlot);
        if (EquipmentSlot != INDEX_NONE)
        {
            Ctx->ConnectionManager->PickupInventoryItemCursor(
                static_cast<uint8>(EquipmentSlot),
                static_cast<int32>(Item->Entry),
                BuildItemLink(Item->Entry));
        }
    }

    return 0;
}

static int L_UseInventoryItem(lua_State* L)
{
    return L_PickupInventoryItem(L);
}

static int L_DropItemOnUnit(lua_State* L)
{
    luaL_checkstring(L, 1);
    auto* Context = WowLuaApi::GetContext(L);
    if (!Context || !Context->ConnectionManager || !Context->EntityManager) return 0;
    auto& Connection = *Context->ConnectionManager;
    const auto* Item = Connection.GetCursorItem();
    const auto* Player = Context->EntityManager->GetLocalPlayer();
    const uint64 Guid = ResolveUnitGuid(L);
    const auto* Target = Context->EntityManager->FindUnit(Guid);
    if (!Item || !Player || Item->GetOwnerGuid() != Player->Guid || !Target ||
        Connection.IsItemInTrade(Item->Guid) || Connection.IsItemInOutgoingMail(Item->Guid)
        || WowLuaApi::IsSocketingItemLocked(Context, Item->Guid)) return 0;

    if (Guid == Player->Guid)
        Connection.AutoEquipCursorItem();
    else if (Target->IsPlayer())
    {
        const auto& Dbc = FDbcStore::Get().ItemUi();
        const auto* LocalFaction = Dbc.ReactionTemplate(Player->GetField(UnitField::FACTIONTEMPLATE));
        const auto* TargetFaction = Dbc.ReactionTemplate(Target->GetField(UnitField::FACTIONTEMPLATE));
        if (Player->GetField64(UnitField::CHARMEDBY) || Target->GetField64(UnitField::CHARMEDBY)
            || (LocalFaction && TargetFaction && LocalFaction->Group != TargetFaction->Group)
            || WowLuaApi::CanUnitAttack(Context, Player, Target)) return 0;
        const auto& Trade = Connection.PacketHandler.CurrentTrade;
        if (Trade.TraderGuid == Guid)
            Connection.AddCursorItemToTrade();
        else if (!Trade.TraderGuid)
            Connection.SendInitiateTrade(static_cast<int64>(Guid));
    }
    else if (Guid == Context->EntityManager->GetLocalPetGuid())
        Connection.FeedCursorItemToPet(Guid);
    return 0;
}

static int L_AutoEquipCursorItem(lua_State* L)
{
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    if (Ctx && Ctx->ConnectionManager)
    {
        Ctx->ConnectionManager->AutoEquipCursorItem();
    }
    return 0;
}

static int L_PutItemInBackpack(lua_State* L)
{
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    if (Ctx && Ctx->ConnectionManager)
    {
        Ctx->ConnectionManager->PlaceCursorIntoFirstFreeContainerSlot(255);
    }
    return 0;
}

static int L_PutItemInBag(lua_State* L)
{
    const int32 BagInventorySlot = static_cast<int32>(luaL_checknumber(L, 1));
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    if (Ctx && Ctx->ConnectionManager)
    {
        Ctx->ConnectionManager->PlaceCursorIntoFirstFreeContainerSlot(NormalizeDestinationBagId(BagInventorySlot));
    }
    return 0;
}

static int L_SplitContainerItem(lua_State* L)
{
    const int32 Bag = static_cast<int32>(luaL_checknumber(L, 1));
    const int32 Slot = static_cast<int32>(luaL_checknumber(L, 2));
    const int32 Count = static_cast<int32>(luaL_checknumber(L, 3));
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    if (!Ctx || !Ctx->ConnectionManager || Count <= 0)
    {
        return 0;
    }

    uint64 ItemGuid = 0;
    FWowItemEntity* Item = nullptr;
    if (ResolveContainerItem(Ctx, Bag, Slot, ItemGuid, Item) && Item && Item->GetStackCount() > Count)
    {
        Ctx->ConnectionManager->PickupBagItemCursor(
            static_cast<uint8>(Bag == 0 ? 255 : Bag),
            static_cast<uint8>(Slot - 1),
            static_cast<int32>(Item->Entry),
            BuildItemLink(Item->Entry),
            static_cast<uint32>(Count));
    }

    return 0;
}

static int L_DeleteCursorItem(lua_State* L)
{
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    if (Ctx && Ctx->ConnectionManager)
    {
        if (!Ctx->ConnectionManager->DeleteCursorItem() &&
            Ctx->ConnectionManager->IsCursorItemDestroyProtected() && Ctx->EventSystem)
        {
            const FString Text = Ctx->EventSystem->ResolveText(TEXT("ERR_ITEM_CANT_BE_DESTROYED"));
            Ctx->EventSystem->FireEvent(TEXT("UI_ERROR_MESSAGE"), {Text});
        }
    }
    return 0;
}

// L_GetInventorySlotInfo defined before RegisterStubs

static int L_GetItemCount(lua_State* L)
{
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    int32 ItemId = static_cast<int32>(luaL_checknumber(L, 1));

    if (Ctx && Ctx->EntityManager)
    {
        FWowPlayerEntity* Player = Ctx->EntityManager->GetLocalPlayer();
        if (Player)
        {
            int32 TotalCount = 0;

            // Check backpack
            for (uint8 i = 0; i < 16; ++i)
            {
                uint64 ItemGuid = Player->GetBackpackItemGuid(i);
                if (ItemGuid != 0)
                {
                    FWowItemEntity* Item = Ctx->EntityManager->FindItem(ItemGuid);
                    if (Item && Item->Entry == static_cast<uint32>(ItemId))
                    {
                        TotalCount += Item->GetStackCount();
                    }
                }
            }

            // Check additional bags
            for (uint8 BagIndex = 1; BagIndex <= 4; ++BagIndex)
            {
                uint64 BagGuid = Player->GetBagGuid(BagIndex);
                if (BagGuid != 0)
                {
                    FWowContainerEntity* Container = Ctx->EntityManager->FindContainer(BagGuid);
                    if (Container)
                    {
                        int32 NumSlots = Container->GetNumSlots();
                        for (int32 SlotIndex = 0; SlotIndex < NumSlots; ++SlotIndex)
                        {
                            uint64 ItemGuid = Container->GetItemGuidAtSlot(SlotIndex);
                            if (ItemGuid != 0)
                            {
                                FWowItemEntity* Item = Ctx->EntityManager->FindItem(ItemGuid);
                                if (Item && Item->Entry == static_cast<uint32>(ItemId))
                                {
                                    TotalCount += Item->GetStackCount();
                                }
                            }
                        }
                    }
                }
            }

            lua_pushnumber(L, TotalCount);
            return 1;
        }
    }

    lua_pushnumber(L, 0);
    return 1;
}

static int L_GetItemIcon(lua_State* L)
{
    lua_pushstring(L, "Interface\\Icons\\INV_Misc_QuestionMark");
    return 1;
}

// ─── Target ─────────────────────────────────────────────────────────────────────
static bool SelectUnit(FWowLuaContext& Context, uint64 Guid)
{
    auto& Connection = *Context.ConnectionManager;
    if (Guid && Connection.HasPendingFriendlySpell())
    {
        Connection.TargetFriendlySpell(Guid);
        return false;
    }
    if (Guid == uint64(Connection.GetTargetGuid())) return false;
    const bool bRestarted = Connection.SetSelectionAndUpdateMelee(static_cast<int64>(Guid));
    if (Context.EventSystem)
    {
        Context.EventSystem->FireEvent(TEXT("PLAYER_TARGET_CHANGED"));
        if (Guid && Connection.PacketHandler.FindUiUnit(Guid))
        {
            Context.EventSystem->FireEvent(TEXT("UNIT_HEALTH"), {TEXT("target")});
            Context.EventSystem->FireEvent(TEXT("UNIT_POWER"), {TEXT("target")});
            Context.EventSystem->FireEvent(TEXT("UNIT_MANA"), {TEXT("target")});
        }
    }
    return bRestarted;
}

static int L_TargetUnit(lua_State* L)
{
    auto* Context = WowLuaApi::GetContext(L);
    if (Context && Context->ConnectionManager && Context->EntityManager)
        if (const uint64 Guid = ResolveUnitGuid(L, 1)) SelectUnit(*Context, Guid);
    return 0;
}

static int L_ClearTarget(lua_State* L)
{
    auto* Context = WowLuaApi::GetContext(L);
    if (Context && Context->ConnectionManager)
        SelectUnit(*Context, 0);
    return 0;
}

static bool IsKnownSelectionUnit(FWowPacketHandler& Handler, uint64 Guid)
{
    const auto* Unit = Handler.FindUiUnit(Guid);
    return Guid && ((Unit && Unit->IsUnit()) || Handler.GroupInfo.FindMember(Guid));
}

template <uint64 UWowConnectionManager::FSelectionHistory::* HistoryGuid>
static int TargetFromHistory(lua_State* L)
{
    auto* Context = WowLuaApi::GetContext(L);
    if (!Context || !Context->ConnectionManager) return 0;
    const auto& History = Context->ConnectionManager->GetSelectionHistory();
    const uint64 Guid = History.*HistoryGuid;
    if ((HistoryGuid == &UWowConnectionManager::FSelectionHistory::Previous && !Guid) ||
        IsKnownSelectionUnit(Context->ConnectionManager->PacketHandler, Guid))
        SelectUnit(*Context, Guid);
    return 0;
}

static int L_AssistUnit(lua_State* L)
{
    auto* Context = WowLuaApi::GetContext(L);
    if (!Context || !Context->ConnectionManager || !Context->EntityManager) return 0;
    const FString Name = UTF8_TO_TCHAR(luaL_optstring(L, 1, "target"));
    auto& Connection = *Context->ConnectionManager;
    const auto* Source = FindNamedUnit(*Context, Name.IsEmpty() ? FString(TEXT("target")) : Name,
        TargetOptionBool(L, 2), [](const FWowUnitEntity*) { return true; });
    if (!Source)
    {
        if (Context->EventSystem)
        {
            const TCHAR* Key = Name.IsEmpty() || Name.Equals(TEXT("target"), ESearchCase::IgnoreCase)
                ? TEXT("ERR_GENERIC_NO_TARGET") : TEXT("ERR_UNIT_NOT_FOUND");
            Context->EventSystem->FireEvent(TEXT("UI_ERROR_MESSAGE"), {Context->EventSystem->ResolveText(Key)});
        }
        return 0;
    }
    const uint64 Guid = Source->GetField64(UnitField::TARGET);
    if (!IsKnownSelectionUnit(Connection.PacketHandler, Guid)) return 0;
    const bool bWasTargeting = Connection.HasPendingFriendlySpell();
    const bool bRestarted = SelectUnit(*Context, Guid);
    if (!bWasTargeting && !bRestarted && WowLuaApi::GetUiPreference(L, TEXT("cvar_assistattack")) != 0
        && Connection.CanContinueMeleeOnTarget.IsBound() && Connection.CanContinueMeleeOnTarget.Execute(Guid))
        Connection.SendAttackSwing(static_cast<int64>(Guid));
    return 0;
}

// ─── Combat ─────────────────────────────────────────────────────────────────────
static int L_AttackTarget(lua_State* L)
{
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    if (Ctx && Ctx->ConnectionManager)
    {
        int64 TargetGuid = Ctx->ConnectionManager->GetTargetGuid();
        if (TargetGuid != 0)
        {
            Ctx->ConnectionManager->SendAttackSwing(TargetGuid);
        }
    }
    return 0;
}

static int L_StopAttack(lua_State* L)
{
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    if (Ctx && Ctx->ConnectionManager)
    {
        Ctx->ConnectionManager->SendAttackStop();
    }
    return 0;
}

// ─── Social ─────────────────────────────────────────────────────────────────────
static int L_GetNumGuildMembers(lua_State* L)
{
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    if (Ctx && Ctx->ConnectionManager)
    {
        const TArray<FWowGuildMember>& GuildRoster = Ctx->ConnectionManager->PacketHandler.GuildRoster;
        lua_pushnumber(L, GuildRoster.Num());
        return 1;
    }

    lua_pushnumber(L, 0);
    return 1;
}

static int L_GetGuildRosterInfo(lua_State* L)
{
    // GetGuildRosterInfo(index) → name, rank, rankIndex, level, class, zone, note, officernote, online, status, classFileName
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    int32 Index = static_cast<int32>(luaL_checknumber(L, 1)) - 1; // Convert 1-based to 0-based

    if (Ctx && Ctx->ConnectionManager && Index >= 0)
    {
        const TArray<FWowGuildMember>& GuildRoster = Ctx->ConnectionManager->PacketHandler.GuildRoster;
        if (Index < GuildRoster.Num())
        {
            const FWowGuildMember& Member = GuildRoster[Index];

            lua_pushstring(L, TCHAR_TO_UTF8(*Member.Name)); // name
            lua_pushstring(L, TCHAR_TO_UTF8(*Member.RankName)); // rank
            lua_pushnumber(L, Member.RankId); // rankIndex
            lua_pushnumber(L, Member.Level); // level

            // Convert class ID to class name
            const char* ClassName = "Unknown";
            const char* ClassFileName = "UNKNOWN";
            if (Member.Class >= 1 && Member.Class <= 11)
            {
                ClassName = WowClassNames[Member.Class];
                ClassFileName = WowClassTokens[Member.Class];
            }
            lua_pushstring(L, ClassName); // class

            // TODO: Look up zone name from AreaTable DBC
            lua_pushstring(L, "Unknown Zone"); // zone

            lua_pushstring(L, TCHAR_TO_UTF8(*Member.PublicNote)); // note
            lua_pushstring(L, TCHAR_TO_UTF8(*Member.OfficerNote)); // officernote
            lua_pushboolean(L, Member.Status > 0 ? 1 : 0); // online

            // Convert status to string
            const char* StatusStr = "Offline";
            switch (Member.Status)
            {
            case 1: StatusStr = "Online"; break;
            case 2: StatusStr = "Away"; break;
            case 3: StatusStr = "Do Not Disturb"; break;
            }
            lua_pushstring(L, StatusStr); // status

            lua_pushstring(L, ClassFileName); // classFileName
            return 11;
        }
    }

    lua_pushstring(L, ""); // name
    lua_pushstring(L, ""); // rank
    lua_pushnumber(L, 0); // rankIndex
    lua_pushnumber(L, 0); // level
    lua_pushstring(L, ""); // class
    lua_pushstring(L, ""); // zone
    lua_pushstring(L, ""); // note
    lua_pushstring(L, ""); // officernote
    lua_pushboolean(L, 0); // online
    lua_pushstring(L, ""); // status
    lua_pushstring(L, ""); // classFileName
    return 11;
}

static int L_GetGuildInfo(lua_State* L)
{
    // GetGuildInfo(unit) → guildName, guildRankName, guildRankIndex
    lua_pushnil(L); // guildName
    lua_pushnil(L); // guildRankName
    lua_pushnumber(L, 0); // guildRankIndex
    return 3;
}

// ─── Quest ──────────────────────────────────────────────────────────────────────
static int L_GetNumQuestLogEntries(lua_State* L)
{
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    if (Ctx && Ctx->ConnectionManager)
    {
        const TArray<FWowQuestLogEntry>& QuestLog = Ctx->ConnectionManager->PacketHandler.QuestLog;
        lua_pushnumber(L, QuestLog.Num()); // numEntries
        lua_pushnumber(L, 25); // numQuests (max quest log size)
        return 2;
    }

    lua_pushnumber(L, 0); // numEntries
    lua_pushnumber(L, 25); // numQuests (max quest log size)
    return 2;
}

static int L_GetQuestLogTitle(lua_State* L)
{
    // GetQuestLogTitle(questIndex) → questTitle, level, questTag, suggestedGroup, isHeader, isCollapsed, isComplete
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    int32 QuestIndex = static_cast<int32>(luaL_checknumber(L, 1)) - 1; // Convert 1-based to 0-based

    if (Ctx && Ctx->ConnectionManager && QuestIndex >= 0)
    {
        const TArray<FWowQuestLogEntry>& QuestLog = Ctx->ConnectionManager->PacketHandler.QuestLog;
        if (QuestIndex < QuestLog.Num())
        {
            const FWowQuestLogEntry& Entry = QuestLog[QuestIndex];

            // TODO: Look up quest details from Quest.dbc
            FString QuestTitle = FString::Printf(TEXT("Quest %d"), Entry.QuestId);
            lua_pushstring(L, TCHAR_TO_UTF8(*QuestTitle)); // questTitle
            lua_pushnumber(L, 1); // level (TODO: get from DBC)
            lua_pushstring(L, ""); // questTag
            lua_pushnumber(L, 0); // suggestedGroup
            lua_pushboolean(L, 0); // isHeader
            lua_pushboolean(L, 0); // isCollapsed
            lua_pushboolean(L, Entry.State == 1 ? 1 : 0); // isComplete
            return 7;
        }
    }

    lua_pushstring(L, ""); // questTitle
    lua_pushnumber(L, 0); // level
    lua_pushstring(L, ""); // questTag
    lua_pushnumber(L, 0); // suggestedGroup
    lua_pushboolean(L, 0); // isHeader
    lua_pushboolean(L, 0); // isCollapsed
    lua_pushboolean(L, 0); // isComplete
    return 7;
}

static int L_GetQuestLogQuestText(lua_State* L)
{
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    // TODO: Get selected quest log entry and return quest text
    lua_pushstring(L, ""); // questText
    return 1;
}

static int L_SelectQuestLogEntry(lua_State* L)
{
    // TODO: Store selected quest log entry for GetQuestLogQuestText
    return 0;
}

static int L_IsQuestComplete(lua_State* L)
{
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    int32 QuestId = static_cast<int32>(luaL_checknumber(L, 1));

    if (Ctx && Ctx->ConnectionManager)
    {
        const TArray<FWowQuestLogEntry>& QuestLog = Ctx->ConnectionManager->PacketHandler.QuestLog;
        for (const FWowQuestLogEntry& Entry : QuestLog)
        {
            if (Entry.QuestId == static_cast<uint32>(QuestId))
            {
                lua_pushboolean(L, Entry.State == 1 ? 1 : 0);
                return 1;
            }
        }
    }

    lua_pushboolean(L, 0);
    return 1;
}

// ─── Misc ─────────────────────────────────────────────────────────────────────
static int L_IsLoggedIn(lua_State* L)
{
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    if (Ctx && Ctx->ConnectionManager)
    {
        lua_pushboolean(L, Ctx->ConnectionManager->GetState() == EWowSessionState::WorldInGame ? 1 : 0);
    }
    else
    {
        lua_pushboolean(L, 0);
    }
    return 1;
}

static int L_GetFramerate(lua_State* L)
{
    float DeltaTime = FApp::GetDeltaTime();
    lua_pushnumber(L, DeltaTime > 0.0f ? 1.0f / DeltaTime : 0.0f);
    return 1;
}

// ─── CVar system ────────────────────────────────────────────────────────────────
static TMap<FString, FString> CVarStorage;

struct FChatWindowOptions
{
    FString Name;
    float FontSize = 14, Alpha = .25f;
    FLinearColor Color = FLinearColor::Black;
    bool Shown = false, Locked = false, Uninteractable = false;
    int32 Dock = 0;
    float Width = 430, Height = 120, OffsetX = 0, OffsetY = 0;
    FString Point;
    TArray<FString> Groups;
};
struct FWowChatWindows
{
    TMap<int32,FChatWindowOptions> Options;
};
static TArray<FString> DefaultChatGroups(int32 WindowId)
{
    // Reset groups use the 12340 s_chatMessageGroups order. TARGETICONS is opt-in.
    if (WindowId == 1) return {
        TEXT("SYSTEM"), TEXT("SYSTEM_NOMENU"), TEXT("SAY"), TEXT("EMOTE"), TEXT("YELL"),
        TEXT("WHISPER"), TEXT("PARTY"), TEXT("PARTY_LEADER"), TEXT("RAID"), TEXT("RAID_LEADER"),
        TEXT("RAID_WARNING"), TEXT("BATTLEGROUND"), TEXT("BATTLEGROUND_LEADER"), TEXT("GUILD"),
        TEXT("OFFICER"), TEXT("MONSTER_SAY"), TEXT("MONSTER_YELL"), TEXT("MONSTER_EMOTE"),
        TEXT("MONSTER_WHISPER"), TEXT("MONSTER_BOSS_EMOTE"), TEXT("MONSTER_BOSS_WHISPER"),
        TEXT("ERRORS"), TEXT("AFK"), TEXT("DND"), TEXT("IGNORED"), TEXT("BG_HORDE"),
        TEXT("BG_ALLIANCE"), TEXT("BG_NEUTRAL"), TEXT("COMBAT_FACTION_CHANGE"), TEXT("SKILL"),
        TEXT("LOOT"), TEXT("MONEY"), TEXT("CHANNEL"), TEXT("ACHIEVEMENT"), TEXT("GUILD_ACHIEVEMENT"),
        TEXT("BN_WHISPER"), TEXT("BN_WHISPER_INFORM"), TEXT("BN_CONVERSATION"), TEXT("BN_INLINE_TOAST_ALERT")
    };
    if (WindowId == 2) return {
        TEXT("OPENING"), TEXT("TRADESKILLS"), TEXT("PET_INFO"), TEXT("COMBAT_XP_GAIN"),
        TEXT("COMBAT_HONOR_GAIN"), TEXT("COMBAT_MISC_INFO")
    };
    return {};
}

static FChatWindowOptions& ChatOptions(lua_State* State)
{
    const int32 Id=luaL_optinteger(State,1,1);
    auto* Context = WowLuaApi::GetContext(State);
    if (!Context) luaL_error(State, "chat window context unavailable");
    if (!Context->ChatWindows) Context->ChatWindows = MakeShared<FWowChatWindows>();
    auto& ChatWindowOptions = Context->ChatWindows->Options;
    auto* Existing=ChatWindowOptions.Find(Id);
    if (!Existing)
    {
        FChatWindowOptions Options; Options.Name=Id==2?TEXT("Combat Log"):TEXT("General");
        Options.Shown=Id==1; Options.Dock=Id>=1 && Id<=2?Id:0;
        Options.Groups = DefaultChatGroups(Id);
        return ChatWindowOptions.Add(Id,MoveTemp(Options));
    }
    return *Existing;
}
static void ClearChatWindowPreferences(lua_State* State)
{
    lua_getglobal(State, "IdleWowUIState");
    if (lua_istable(State, -1))
    {
        lua_pushnil(State);
        while (lua_next(State, -2) != 0)
        {
            lua_pop(State, 1);
            if (lua_type(State, -1) != LUA_TSTRING) continue;
            const char* Key = lua_tostring(State, -1);
            if (FCStringAnsi::Strncmp(Key, "chat_color_", 11) == 0 ||
                FCStringAnsi::Strncmp(Key, "chat_class_color_", 17) == 0 ||
                FCStringAnsi::Strncmp(Key, "channelFilter_", 14) == 0)
            {
                // Lua 5.1 allows removing the current entry during lua_next.
                lua_pushvalue(State, -1);
                lua_pushnil(State);
                lua_rawset(State, -4);
            }
        }
    }
    lua_pop(State, 1);
}

static int ResetChatWindows(lua_State* State)
{
    auto* Context = WowLuaApi::GetContext(State);
    if (!Context) return 0;
    if (!Context->ChatWindows) Context->ChatWindows = MakeShared<FWowChatWindows>();
    auto& Windows = Context->ChatWindows->Options;
    for (int32 Id = 1; Id <= 10; ++Id)
    {
        FChatWindowOptions Defaults;
        Defaults.FontSize = 0;
        Defaults.Alpha = 40.f / 255.f;
        Defaults.Locked = true;
        if (Id <= 2)
        {
            Defaults.Shown = true;
            Defaults.Dock = Id;
        }
        Defaults.Groups = DefaultChatGroups(Id);
        Windows.Add(Id, MoveTemp(Defaults));
    }

    ClearChatWindowPreferences(State);
    WowLuaApi::ResetChatWindowChannelFilters(State);
    if (Context->EventSystem)
    {
        Context->EventSystem->FireEvent(TEXT("UPDATE_CHAT_WINDOWS"));
        WowChatColors::Publish(State, *Context->EventSystem, true);
    }
    return 0;
}

static bool ChatOptionBool(lua_State* State,int32 Index)
{
    return lua_isnumber(State,Index)?lua_tonumber(State,Index)!=0:lua_toboolean(State,Index)!=0;
}

static int SetChatWindowGroup(lua_State* L, bool bEnabled)
{
    const int32 Window = luaL_checkinteger(L, 1);
    const char* Name = luaL_checkstring(L, 2);
    if (Window < 1 || Window > 10) return 0;
    const FString Group = FString(UTF8_TO_TCHAR(Name)).ToUpper();
    lua_getglobal(L, "ChatTypeGroup");
    if (!lua_istable(L, -1)) { lua_pop(L, 1); return 0; }
    lua_getfield(L, -1, TCHAR_TO_UTF8(*Group));
    const bool bKnownGroup = lua_istable(L, -1);
    lua_pop(L, 2);
    if (bKnownGroup)
    {
        auto& Groups = ChatOptions(L).Groups;
        if (bEnabled) Groups.AddUnique(Group);
        else Groups.Remove(Group);
    }
    return 0;
}

static FString NormalizeCVarName(const FString& Name)
{
    return Name.ToLower();
}

static FString GetDefaultCVarValue(const FString& Name)
{
    static const TMap<FString, FString> ExplicitDefaults = {
        { TEXT("deselectonclick"), TEXT("1") },
        { TEXT("questpoi"), TEXT("1") },
        { TEXT("calendarshowweeklyholidays"), TEXT("1") },
        { TEXT("calendarshowdarkmoon"), TEXT("1") },
        { TEXT("calendarshowbattlegrounds"), TEXT("0") },
        { TEXT("unitnamenpc"), TEXT("0") },
        { TEXT("buffdurations"), TEXT("1") },
        { TEXT("ubertooltips"), TEXT("1") },
        { TEXT("showarenaenemyframes"), TEXT("1") },
        { TEXT("showarenaenemycastbar"), TEXT("1") },
        { TEXT("minimaptrackedinfo"), TEXT("") },
        { TEXT("minimapzoom"), FString::FromInt(FWowFrameManager::DefaultMinimapZoom) },
        { TEXT("minimapinsidezoom"), FString::FromInt(FWowFrameManager::DefaultMinimapZoom) },
        { TEXT("rotateminimap"), TEXT("0") },
        { TEXT("minimapportalmax"), TEXT("99") },
        { TEXT("miniworldmap"), TEXT("0") },
        { TEXT("advancedworldmap"), TEXT("0") },
        { TEXT("worldmapopacity"), TEXT("0") },
        { TEXT("trackerfilter"), TEXT("7") },
        { TEXT("chatstyle"), TEXT("classic") },
        { TEXT("chatmousescroll"), TEXT("1") },
        { TEXT("calendarshowlockouts"), TEXT("1") },
        { TEXT("lasttalkedtogm"), TEXT("") },
        { TEXT("uiscale"), TEXT("1") },
        { TEXT("playerstatustext"), TEXT("1") },
        { TEXT("conversationmode"), TEXT("inline") },
        { TEXT("showtimestamps"), TEXT("none") },
        { TEXT("locale"), TEXT("enUS") },
        { TEXT("targetoftargetmode"), TEXT("5") },
        { TEXT("displayworldpvpobjectives"), TEXT("2") },
        { TEXT("threatwarning"), TEXT("3") },
        { TEXT("combattextfloatmode"), TEXT("1") },
        { TEXT("enablecombattext"), TEXT("1") },
        { TEXT("combatdamage"), TEXT("1") },
        { TEXT("combathealing"), TEXT("1") },
        { TEXT("combatlogperiodicspells"), TEXT("1") },
        { TEXT("petmeleedamage"), TEXT("1") },
        { TEXT("petspelldamage"), TEXT("1") },
        { TEXT("fctlowmanahealth"), TEXT("1") },
        { TEXT("camerasmoothstyle"), TEXT("0") },
        { TEXT("camerasmoothtrackingstyle"), TEXT("0") },
        { TEXT("enablevoicechat"), TEXT("0") },
        { TEXT("enablemicrophone"), TEXT("0") },
        { TEXT("voicechatmode"), TEXT("0") },
        { TEXT("pushtotalkbutton"), TEXT("") },
        { TEXT("pushtotalksound"), TEXT("1") },
        { TEXT("voiceactivationsensitivity"), TEXT("0.5") },
        { TEXT("sound_outputdriverindex"), TEXT("0") },
        { TEXT("sound_voicechatinputdriverindex"), TEXT("0") },
        { TEXT("sound_voicechatoutputdriverindex"), TEXT("0") },
        { TEXT("sound_numchannels"), TEXT("32") },
        { TEXT("sound_outputquality"), TEXT("1") },
        { TEXT("sound_mastervolume"), TEXT("1") },
        { TEXT("sound_musicvolume"), TEXT("1") },
        { TEXT("sound_ambiencevolume"), TEXT("1") },
        { TEXT("sound_sfxvolume"), TEXT("1") },
        { TEXT("chatsoundvolume"), TEXT("1") },
        { TEXT("chatmusicvolume"), TEXT("1") },
        { TEXT("chatambiencevolume"), TEXT("1") },
        { TEXT("inboundchatvolume"), TEXT("1") },
        { TEXT("outboundchatvolume"), TEXT("1") },
        { TEXT("sound_enableallsound"), TEXT("1") },
        { TEXT("sound_enablemusic"), TEXT("1") },
        { TEXT("sound_enableambience"), TEXT("1") },
        { TEXT("sound_enablesfx"), TEXT("1") },
        { TEXT("sound_enableerrorspeech"), TEXT("1") },
        { TEXT("sound_enableemotesounds"), TEXT("1") },
        { TEXT("sound_enablepetsounds"), TEXT("1") },
        { TEXT("sound_enablehardware"), TEXT("1") },
        { TEXT("sound_enablereverb"), TEXT("1") },
        { TEXT("sound_enabledspeffects"), TEXT("1") },
        { TEXT("sound_enablesoftwarehrtf"), TEXT("0") },
        { TEXT("sound_enablesoundwhengameisinbg"), TEXT("0") },
        { TEXT("sound_listeneratcharacter"), TEXT("0") },
        { TEXT("sound_zonemusicnodelay"), TEXT("0") },
    };

    const FString Normalized = NormalizeCVarName(Name);
    if (Normalized == TEXT("assistattack")) return TEXT("0");
    if (const FString* Explicit = ExplicitDefaults.Find(Normalized))
    {
        return *Explicit;
    }
    if(Normalized==TEXT("playerstatleftdropdown") || Normalized==TEXT("playerstatrightdropdown")) return TEXT("");

    if (Normalized.Contains(TEXT("driverindex")))
    {
        return TEXT("0");
    }

    if (Normalized.Contains(TEXT("volume")))
    {
        return TEXT("1");
    }

    if (Normalized.Contains(TEXT("style")) || Normalized.Contains(TEXT("mode")))
    {
        return TEXT("0");
    }

    if (Normalized.StartsWith(TEXT("sound_enable")))
    {
        return TEXT("1");
    }

    if (Normalized.StartsWith(TEXT("show"))
        || Normalized.StartsWith(TEXT("display"))
        || Normalized.StartsWith(TEXT("auto"))
        || Normalized.StartsWith(TEXT("enable"))
        || Normalized.StartsWith(TEXT("nameplate"))
        || Normalized.StartsWith(TEXT("unitname"))
        || Normalized.StartsWith(TEXT("fct"))
        || Normalized.StartsWith(TEXT("camera"))
        || Normalized.StartsWith(TEXT("chat"))
        || Normalized.StartsWith(TEXT("threat"))
        || Normalized.StartsWith(TEXT("combat"))
        || Normalized.StartsWith(TEXT("mouse"))
        || Normalized.StartsWith(TEXT("movie"))
        || Normalized.StartsWith(TEXT("loot"))
        || Normalized.StartsWith(TEXT("guild"))
        || Normalized.StartsWith(TEXT("showtoast")))
    {
        return TEXT("0");
    }

    return TEXT("0");
}

static FString GetCurrentOrDefaultCVarValue(const FString& Name)
{
    const FString Normalized = NormalizeCVarName(Name);
    if (const FString* Value = CVarStorage.Find(Normalized))
    {
        return *Value;
    }

    return GetDefaultCVarValue(Name);
}

static int L_SetCVar(lua_State* L)
{
    const char* name = luaL_checkstring(L, 1);
    const char* value = lua_isboolean(L,2)?(lua_toboolean(L,2)?"1":"0"):luaL_checkstring(L, 2);
    CVarStorage.Add(NormalizeCVarName(UTF8_TO_TCHAR(name)), UTF8_TO_TCHAR(value));
    return 0;
}

static int L_GetCVar(lua_State* L)
{
    const char* name = luaL_checkstring(L, 1);
    const FString Value = GetCurrentOrDefaultCVarValue(UTF8_TO_TCHAR(name));
    FTCHARToUTF8 Conv(*Value);
    lua_pushstring(L, Conv.Get());
    return 1;
}

static int L_GetCVarBool(lua_State* L)
{
    const char* name = luaL_checkstring(L, 1);
    const FString Value = GetCurrentOrDefaultCVarValue(UTF8_TO_TCHAR(name));
    lua_pushboolean(L, Value.Equals(TEXT("1")) || Value.ToBool() ? 1 : 0);
    return 1;
}

static int L_GetCVarDefault(lua_State* L)
{
    const char* name = luaL_checkstring(L, 1);
    const FString Value = GetDefaultCVarValue(UTF8_TO_TCHAR(name));
    FTCHARToUTF8 Conv(*Value);
    lua_pushstring(L, Conv.Get());
    return 1;
}

static int L_RegisterForSaveVariables(lua_State* L)
{
    // For addon saved variables
    return 0;
}

// ─── Sound and misc functions ───────────────────────────────────────────────────
static int L_PlaySound(lua_State* L)
{
    // WoW PlaySound accepts both number (sound ID) and string (sound name)
    if (lua_isnumber(L, 1))
    {
        UE_LOG(LogWowLuaStub, Verbose, TEXT("PlaySound(%d)"), (int)lua_tonumber(L, 1));
    }
    else if (lua_isstring(L, 1))
    {
        UE_LOG(LogWowLuaStub, Verbose, TEXT("PlaySound('%s')"), UTF8_TO_TCHAR(lua_tostring(L, 1)));
    }
    return 0;
}

static int L_PlaySoundFile(lua_State* L)
{
    const char* SoundPath = luaL_checkstring(L, 1);

    // TODO: Integrate with WowAudioManager when available through game context
    // For now, just log the sound request for debugging
    UE_LOG(LogWowLuaStub, Log, TEXT("PlaySoundFile(%s) called"), UTF8_TO_TCHAR(SoundPath));
    return 0;
}

static int L_StopMusic(lua_State* L)
{
    // TODO: Stop music through UE5 audio system
    return 0;
}

static int L_SetPortraitTexture(lua_State* L)
{
    auto* C=WowLuaApi::GetContext(L);
    if(!C || !C->FrameManager || !C->FrameManager->OnPortrait) return 0;
    FString Name;
    if(lua_istable(L,1)) { lua_getfield(L,1,"__name"); if(lua_isstring(L,-1)) Name=UTF8_TO_TCHAR(lua_tostring(L,-1)); lua_pop(L,1); }
    else if(lua_isstring(L,1)) Name=UTF8_TO_TCHAR(lua_tostring(L,1));
    auto* Entity=ResolveUnit(L,2);
    if(!Name.IsEmpty()) C->FrameManager->OnPortrait(Name,C->FrameManager->GetNamedTexture(Name),Entity?Entity->Guid:0);
    return 0;
}
static int L_SetPortraitToTexture(lua_State* L)
{
    // Stock MailFrame passes a global name; other callers pass the region itself.
    lua_settop(L,2);
    if(lua_isstring(L,1)) { lua_getglobal(L,lua_tostring(L,1)); lua_replace(L,1); }
    luaL_checktype(L,1,LUA_TTABLE);
    lua_getfield(L,1,"SetTexture"); lua_pushvalue(L,1); lua_pushvalue(L,2); lua_call(L,2,0);
    return 0;
}

static int L_GetMoneyString(lua_State* L)
{
    int32 copper = static_cast<int32>(luaL_checknumber(L, 1));
    int32 gold = copper / 10000;
    int32 silver = (copper % 10000) / 100;
    copper = copper % 100;

    FString Result;
    if (gold > 0)
        Result += FString::Printf(TEXT("%dg"), gold);
    if (silver > 0)
        Result += FString::Printf(TEXT("%ds"), silver);
    if (copper > 0)
        Result += FString::Printf(TEXT("%dc"), copper);
    if (Result.IsEmpty())
        Result = TEXT("0c");

    FTCHARToUTF8 Conv(*Result);
    lua_pushstring(L, Conv.Get());
    return 1;
}

static uint32 CoinAmount(lua_State* L)
{
    const double Value=luaL_checknumber(L,1); return uint32(FMath::Clamp(FMath::IsFinite(Value)?Value:0.,0.,double(MAX_int32)));
}
FString WowLuaApi::CoinIcon(uint32 Amount)
{
    const TCHAR* Icon=Amount<10?TEXT("05"):Amount<100?TEXT("06"):Amount<1000?TEXT("03"):Amount<10000?TEXT("04"):Amount<100000?TEXT("01"):TEXT("02");
    return FString(TEXT("Interface\\Icons\\INV_Misc_Coin_"))+Icon;
}
static int L_GetCoinIcon(lua_State* L)
{
    lua_pushstring(L,TCHAR_TO_UTF8(*WowLuaApi::CoinIcon(CoinAmount(L)))); return 1;
}
static int CoinString(lua_State* L,bool Textures)
{
    const uint32 Amount=CoinAmount(L),Parts[]={Amount%100,(Amount/100)%100,Amount/10000};
    const int32 Height=Textures?FMath::Clamp(int32(luaL_optnumber(L,2,14)),0,128):0;
    const FString Separator=Textures?TEXT(" "):UTF8_TO_TCHAR(luaL_optstring(L,2,", ")); FString Result;
    static const char* Tokens[]={"COPPER_AMOUNT","SILVER_AMOUNT","GOLD_AMOUNT"};
    static const char* TextureTokens[]={"COPPER_AMOUNT_TEXTURE","SILVER_AMOUNT_TEXTURE","GOLD_AMOUNT_TEXTURE"};
    static const TCHAR* Names[]={TEXT("Copper"),TEXT("Silver"),TEXT("Gold")};
    for(int32 I=2;I>=0;--I)
    {
        if(!Parts[I] && !(Textures && !Amount && !I)) continue;
        lua_getglobal(L,Textures?TextureTokens[I]:Tokens[I]);
        const FString Fallback=Textures?FString::Printf(TEXT("%%d|TInterface\\MoneyFrame\\UI-%sIcon:%%d:%%d|t"),Names[I]):FString::Printf(TEXT("%%d %s"),Names[I]);
        const FString Format=lua_isstring(L,-1)?UTF8_TO_TCHAR(lua_tostring(L,-1)):Fallback; lua_pop(L,1);
        lua_getglobal(L,"format"); lua_pushstring(L,TCHAR_TO_UTF8(*Format)); lua_pushinteger(L,Parts[I]);
        if(Textures) {lua_pushinteger(L,Height); lua_pushinteger(L,Height);}
        lua_call(L,Textures?4:2,1);
        if(!Result.IsEmpty()) Result+=Separator; Result+=UTF8_TO_TCHAR(lua_tostring(L,-1)); lua_pop(L,1);
    }
    lua_pushstring(L,TCHAR_TO_UTF8(*Result)); return 1;
}
static int L_GetCoinText(lua_State* L) { return CoinString(L,false); }
static int L_GetCoinTextureString(lua_State* L)
{
    return CoinString(L,true);
}

static int L_BreakUpLargeNumbers(lua_State* L)
{
    int32 number = static_cast<int32>(luaL_checknumber(L, 1));
    FString Result = FString::Printf(TEXT("%d"), number);

    // Add commas for thousands separators
    int32 Len = Result.Len();
    if (Len > 3)
    {
        FString Formatted;
        for (int32 i = 0; i < Len; i++)
        {
            if (i > 0 && (Len - i) % 3 == 0)
                Formatted += TEXT(",");
            Formatted += Result[i];
        }
        Result = Formatted;
    }

    FTCHARToUTF8 Conv(*Result);
    lua_pushstring(L, Conv.Get());
    return 1;
}
struct FWowAddonCatalog
{
    FMpqManager* Mpq = nullptr;
    FWowLuaVM* LuaVM = nullptr;
    TArray<FString> IndexedNames;
    struct FEntry
    {
        FString Name;
        FWowTocData Toc;
        bool bBundled;
    };
    TMap<FString, FEntry> AddonsByName;
};

void WowLuaApi::SetAddonLoaderContext(FMpqManager* Mpq, FWowLuaVM& LuaVM)
{
    FWowLuaContext* Context = GetContext(LuaVM.GetState());
    if (!Context) return;

    auto Catalog = MakeShared<FWowAddonCatalog>();
    Catalog->Mpq = Mpq;
    Catalog->LuaVM = &LuaVM;
    for (const FString& Name : FWowAddonLoader::DiscoverAddons(Mpq))
    {
        FWowTocData Toc;
        if (FWowAddonLoader::ReadAddonToc(Mpq, Name, Toc))
        {
            const bool bBundled = FWowAddonLoader::IsBundledAddon(Mpq, Name);
            if (!bBundled) Catalog->IndexedNames.Add(Name);
            Catalog->AddonsByName.Add(Name, FWowAddonCatalog::FEntry{Name, MoveTemp(Toc), bBundled});
        }
    }
    Catalog->IndexedNames.Sort();
    Context->AddonCatalog = MoveTemp(Catalog);
}

static bool PushAddonChoices(lua_State* L, bool bCreate)
{
    lua_getglobal(L, "IdleWowUIState");
    if (!lua_istable(L, -1))
    {
        lua_pop(L, 1);
        if (!bCreate) return false;
        lua_newtable(L);
        lua_pushvalue(L, -1);
        lua_setglobal(L, "IdleWowUIState");
    }
    lua_pushliteral(L, "addonEnabled");
    lua_rawget(L, -2);
    if (!lua_istable(L, -1))
    {
        lua_pop(L, 1);
        if (!bCreate)
        {
            lua_pop(L, 1);
            return false;
        }
        lua_newtable(L);
        lua_pushliteral(L, "addonEnabled");
        lua_pushvalue(L, -2);
        lua_rawset(L, -4);
    }
    lua_remove(L, -2);
    return true;
}

bool WowLuaApi::IsAddonEnabled(lua_State* L, const FString& Name, bool bEnabledByDefault)
{
    if (!L || !PushAddonChoices(L, false)) return bEnabledByDefault;
    lua_pushstring(L, TCHAR_TO_UTF8(*Name.ToLower()));
    lua_rawget(L, -2);
    const bool bEnabled = lua_isboolean(L, -1) ? lua_toboolean(L, -1) != 0 : bEnabledByDefault;
    lua_pop(L, 2);
    return bEnabled;
}

static void SetAddonChoice(lua_State* L, const FString& Name, bool bEnabled)
{
    PushAddonChoices(L, true);
    lua_pushstring(L, TCHAR_TO_UTF8(*Name.ToLower()));
    lua_pushboolean(L, bEnabled);
    lua_rawset(L, -3);
    lua_pop(L, 1);
}

static const FWowAddonCatalog* GetAddonCatalog(lua_State* L)
{
    const FWowLuaContext* Context = WowLuaApi::GetContext(L);
    return Context ? Context->AddonCatalog.Get() : nullptr;
}

FString WowLuaApi::ResolveInstalledAddonName(lua_State* L, const FString& Name)
{
    const auto* Catalog = GetAddonCatalog(L);
    const auto* Entry = Catalog ? Catalog->AddonsByName.Find(Name) : nullptr;
    return Entry ? Entry->Name : Name;
}

static FString GetAddonArgument(lua_State* L, const FWowAddonCatalog* Catalog, const char* Function)
{
    if (lua_isnumber(L, 1))
    {
        const int32 Count = Catalog ? Catalog->IndexedNames.Num() : 0;
        const double Index = lua_tonumber(L, 1);
        if (!(Index >= 1 && Index < Count + 1.0))
        {
            luaL_error(L, "AddOn index must be in the range of 1 to %d", Count);
            return {};
        }
        return Catalog->IndexedNames[static_cast<int32>(Index) - 1];
    }
    if (const char* Name = lua_tostring(L, 1)) return UTF8_TO_TCHAR(Name);
    luaL_error(L, "Usage: %s(index or \"name\")", Function);
    return {};
}

static int L_UpdateAddOnMemoryUsage(lua_State* L)
{
    if (auto* VM = FWowLuaVM::FromState(L)) VM->UpdateAddonMemoryUsage();
    return 0;
}

static int L_GetAddOnMemoryUsage(lua_State* L)
{
    const FString Name = GetAddonArgument(L, GetAddonCatalog(L), "GetAddOnMemoryUsage");
    const auto* VM = FWowLuaVM::FromState(L);
    const SIZE_T Bytes = VM ? VM->GetAddonMemoryUsage(Name) : 0;
    lua_pushnumber(L, static_cast<double>(Bytes) / 1024.0);
    return 1;
}

static int L_GetNumAddOns(lua_State* L)
{
    const auto* Catalog = GetAddonCatalog(L);
    lua_pushinteger(L, Catalog ? Catalog->IndexedNames.Num() : 0);
    return 1;
}

static int L_GetAddOnInfo(lua_State* L)
{
    const auto* Catalog = GetAddonCatalog(L);
    const FString Name = GetAddonArgument(L, Catalog, "GetAddOnInfo");
    const auto* Entry = Catalog ? Catalog->AddonsByName.Find(Name) : nullptr;
    const FWowTocData* Toc = Entry ? &Entry->Toc : nullptr;
    lua_pushstring(L, TCHAR_TO_UTF8(*Name));
    if (Toc)
    {
        lua_pushstring(L, TCHAR_TO_UTF8(*Toc->Title));
        if (Toc->Notes.IsEmpty()) lua_pushnil(L);
        else lua_pushstring(L, TCHAR_TO_UTF8(*Toc->Notes));
    }
    else
    {
        lua_pushnil(L);
        lua_pushnil(L);
    }
    if (Toc && WowLuaApi::IsAddonEnabled(L, Name, !Toc->bDisabled)) lua_pushinteger(L, 1);
    else lua_pushnil(L);

    const FString Error = Toc ? FWowAddonLoader::GetAddonLoadError(Name, Catalog->Mpq, L) : TEXT("MISSING");
    if (Error.IsEmpty())
    {
        lua_pushinteger(L, 1);
        lua_pushnil(L);
    }
    else
    {
        lua_pushnil(L);
        lua_pushstring(L, TCHAR_TO_UTF8(*Error));
    }
    lua_pushstring(L, Entry && Entry->bBundled ? "SECURE" : "INSECURE");
    return 7;
}

static int L_IsAddOnLoaded(lua_State* L)
{
    const FString Name = GetAddonArgument(L, GetAddonCatalog(L), "IsAddOnLoaded");
    if (FWowAddonLoader::HasAddonStartedLoading(L, Name)) lua_pushinteger(L, 1);
    else lua_pushnil(L);
    if (FWowAddonLoader::IsAddonLoaded(L, Name)) lua_pushinteger(L, 1);
    else lua_pushnil(L);
    return 2;
}

static int SetAddonEnabled(lua_State* L, bool bEnabled)
{
    const auto* Catalog = GetAddonCatalog(L);
    const FString Name = GetAddonArgument(L, Catalog, bEnabled ? "EnableAddOn" : "DisableAddOn");
    if (Catalog && Catalog->AddonsByName.Contains(Name)) SetAddonChoice(L, Name, bEnabled);
    return 0;
}

static int SetAllAddonsEnabled(lua_State* L, bool bEnabled)
{
    if (const auto* Catalog = GetAddonCatalog(L))
    {
        for (const FString& Name : Catalog->IndexedNames) SetAddonChoice(L, Name, bEnabled);
    }
    return 0;
}

static int L_LoadAddOn(lua_State* L)
{
    FWowLuaContext* Context = WowLuaApi::GetContext(L);
    const auto* Catalog = GetAddonCatalog(L);
    const FString Name = GetAddonArgument(L, Catalog, "LoadAddOn");
    if (FWowAddonLoader::HasAddonStartedLoading(L, Name))
    {
        lua_pushinteger(L, 1);
        lua_pushnil(L);
        return 2;
    }
    FString Error = FWowAddonLoader::GetAddonLoadError(Name, Catalog ? Catalog->Mpq : nullptr, L);
    if (Error.IsEmpty())
    {
        if (Catalog && FWowAddonLoader::LoadAddon(Name, Catalog->Mpq, Catalog->LuaVM,
            Context->FrameManager, Context->EventSystem))
        {
            lua_pushinteger(L, 1);
            lua_pushnil(L);
            return 2;
        }
        Error = TEXT("UNKNOWN_ERROR");
    }

    lua_pushnil(L);
    lua_pushstring(L, TCHAR_TO_UTF8(*Error));
    return 2;
}
static int L_GetNumBindings(lua_State* L)
{
    // Return basic number of hardcoded bindings
    lua_pushnumber(L, 10);
    return 1;
}

static int L_GetBinding(lua_State* L)
{
    // GetBinding(index) → category, action
    int32 Index = static_cast<int32>(luaL_checknumber(L, 1));

    // Hardcoded basic bindings
    const char* Categories[] = { "MOVEMENT", "ACTIONBAR", "TARGETING", "CAMERA", "COMBAT" };
    const char* Actions[] = { "MOVEFORWARD", "ACTIONBUTTON1", "TARGETNEARESTENEMY", "CAMERAZOOMIN", "STARTATTACK" };

    if (Index >= 1 && Index <= 5)
    {
        lua_pushstring(L, Categories[Index - 1]); // category
        lua_pushstring(L, Actions[Index - 1]); // action
        return 2;
    }

    lua_pushnil(L);
    lua_pushnil(L);
    return 2;
}

static int L_GetBindingKey(lua_State* L)
{
    const char* Action = luaL_checkstring(L, 1);

    // Hardcoded key bindings for common actions
    if (strcmp(Action, "MOVEFORWARD") == 0)
    {
        lua_pushstring(L, "W");
    }
    else if (strcmp(Action, "ACTIONBUTTON1") == 0)
    {
        lua_pushstring(L, "1");
    }
    else if (strcmp(Action, "TARGETNEARESTENEMY") == 0)
    {
        lua_pushstring(L, "TAB");
    }
    else if (strcmp(Action, "STARTATTACK") == 0)
    {
        lua_pushstring(L, "SPACE");
    }
    else
    {
        lua_pushnil(L);
    }
    return 1;
}
STUB_RETURN_NIL(GetBindingAction)
STUB_RETURN_NONE(SetBinding)
STUB_RETURN_NONE(SaveBindings)

// ─── Shapeshift Forms ──────────────────────────────────────────────────────────
static int L_GetNumShapeshiftForms(lua_State* L)
{
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    if (Ctx && Ctx->EntityManager)
    {
        FWowPlayerEntity* Player = Ctx->EntityManager->GetLocalPlayer();
        if (Player)
        {
            uint8 ClassId = Player->GetClassId();
            // Druid (class 11) has forms, others typically don't
            if (ClassId == 11) // Druid
            {
                lua_pushnumber(L, 4); // Bear, Aquatic, Cat, Travel forms
                return 1;
            }
        }
    }
    lua_pushnumber(L, 0);
    return 1;
}

static int L_GetShapeshiftFormInfo(lua_State* L)
{
    // GetShapeshiftFormInfo(index) → texture, name, isActive, isCastable
    int32 Index = static_cast<int32>(luaL_checknumber(L, 1));

    // Hardcoded druid forms for now
    const char* FormTextures[] = { "", "Interface\\Icons\\Ability_Racial_BearForm",
                                   "Interface\\Icons\\Ability_Druid_AquaticForm",
                                   "Interface\\Icons\\Ability_Druid_CatForm",
                                   "Interface\\Icons\\Ability_Druid_TravelForm" };
    const char* FormNames[] = { "", "Bear Form", "Aquatic Form", "Cat Form", "Travel Form" };

    if (Index >= 1 && Index <= 4)
    {
        lua_pushstring(L, FormTextures[Index]); // texture
        lua_pushstring(L, FormNames[Index]); // name
        lua_pushboolean(L, 0); // isActive (TODO: check current form)
        lua_pushboolean(L, 1); // isCastable
        return 4;
    }

    lua_pushnil(L); // texture
    lua_pushstring(L, ""); // name
    lua_pushboolean(L, 0); // isActive
    lua_pushboolean(L, 0); // isCastable
    return 4;
}

// ─── Map Functions ──────────────────────────────────────────────────────────────
static int L_GetRealZoneText(lua_State* L)
{
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    if (Ctx && Ctx->ConnectionManager)
    {
        // TODO: Implement proper zone tracking via SMSG_ZONE_CHANGED packets
        // For now, return a sensible default zone name for a human starting area
        // This replaces any "Unknown" fallbacks with a proper zone name
        lua_pushstring(L, "Elwynn Forest");
        return 1;
    }
    lua_pushstring(L, "Elwynn Forest");
    return 1;
}

static int L_GetSubZoneText(lua_State* L)
{
    // Return the same as zone text for now as suggested
    return L_GetRealZoneText(L);
}

static int L_GetMinimapZoneText(lua_State* L)
{
    // Usually same as zone text
    return L_GetRealZoneText(L);
}

static int L_GetZonePVPInfo(lua_State* L)
{
    // GetZonePVPInfo() → pvpType, isFFA, faction
    lua_pushstring(L, "friendly"); // pvpType
    lua_pushboolean(L, 0); // isFFA
    lua_pushstring(L, "Alliance"); // faction
    return 3;
}

// ─── Talent Functions ───────────────────────────────────────────────────────────
static int L_GetNumTalentTabs(lua_State* L)
{
    // Most classes have 3 talent trees
    lua_pushnumber(L, 3);
    return 1;
}

static int L_GetTalentTabInfo(lua_State* L)
{
    // GetTalentTabInfo(tab) → name, icon, pointsSpent, fileName
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    int32 TabIndex = static_cast<int32>(luaL_checknumber(L, 1));

    if (Ctx && Ctx->EntityManager)
    {
        FWowPlayerEntity* Player = Ctx->EntityManager->GetLocalPlayer();
        if (Player)
        {
            uint8 ClassId = Player->GetClassId();

            // Get talent tabs for this class from TalentTab DBC
            const FTalentTabDbc& TalentTabs = FDbcStore::Get().TalentTabs();
            int32 TabCount = 0;
            for (const FTalentTabDbcEntry& TabEntry : TalentTabs.GetAll())
            {
                uint32 ClassMask = 1u << (ClassId - 1);
                if ((TabEntry.ClassMask & ClassMask) != 0)
                {
                    if (TabCount == TabIndex - 1) // Convert 1-based to 0-based
                    {
                        lua_pushstring(L, TCHAR_TO_UTF8(*TabEntry.Name)); // name
                        FString IconPath = FString::Printf(TEXT("Interface\\Icons\\Spell_Icon_%d"), TabEntry.SpellIcon);
                        lua_pushstring(L, TCHAR_TO_UTF8(*IconPath)); // icon
                        lua_pushnumber(L, 0); // pointsSpent (TODO: calculate from talents)
                        lua_pushstring(L, TCHAR_TO_UTF8(*TabEntry.InternalName)); // fileName
                        return 4;
                    }
                    TabCount++;
                }
            }
        }
    }

    // Fallback
    const char* TabNames[] = { "Tree 1", "Tree 2", "Tree 3" };
    if (TabIndex >= 1 && TabIndex <= 3)
    {
        lua_pushstring(L, TabNames[TabIndex - 1]); // name
        lua_pushstring(L, "Interface\\Icons\\INV_Misc_QuestionMark"); // icon
        lua_pushnumber(L, 0); // pointsSpent
        lua_pushstring(L, TabNames[TabIndex - 1]); // fileName
        return 4;
    }

    lua_pushstring(L, ""); // name
    lua_pushstring(L, ""); // icon
    lua_pushnumber(L, 0); // pointsSpent
    lua_pushstring(L, ""); // fileName
    return 4;
}

static int L_GetNumTalents(lua_State* L)
{
    // GetNumTalents(tab) → numTalents
    // Each talent tree typically has around 30-35 talents
    lua_pushnumber(L, 30);
    return 1;
}

static int L_GetTalentInfo(lua_State* L)
{
    // GetTalentInfo(tab, index) → name, icon, tier, column, rank, maxRank, isExceptional, meetsPrereq
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    int32 TabIndex = static_cast<int32>(luaL_checknumber(L, 1));
    int32 TalentIndex = static_cast<int32>(luaL_checknumber(L, 2));

    if (Ctx && Ctx->ConnectionManager)
    {
        // TODO: Look up talent from Talent DBC and player's talent data
        const TArray<FWowTalentInfo>& PlayerTalents = Ctx->ConnectionManager->PacketHandler.Talents;

        // For now, return placeholder data
        FString TalentName = FString::Printf(TEXT("Talent %d-%d"), TabIndex, TalentIndex);
        lua_pushstring(L, TCHAR_TO_UTF8(*TalentName)); // name
        lua_pushstring(L, "Interface\\Icons\\INV_Misc_QuestionMark"); // icon
        lua_pushnumber(L, (TalentIndex - 1) / 4 + 1); // tier (row)
        lua_pushnumber(L, (TalentIndex - 1) % 4 + 1); // column
        lua_pushnumber(L, 0); // rank
        lua_pushnumber(L, 5); // maxRank
        lua_pushboolean(L, 0); // isExceptional
        lua_pushboolean(L, 1); // meetsPrereq
        return 8;
    }

    lua_pushstring(L, ""); // name
    lua_pushstring(L, ""); // icon
    lua_pushnumber(L, 1); // tier
    lua_pushnumber(L, 1); // column
    lua_pushnumber(L, 0); // rank
    lua_pushnumber(L, 1); // maxRank
    lua_pushboolean(L, 0); // isExceptional
    lua_pushboolean(L, 0); // meetsPrereq
    return 8;
}

// GetInventorySlotInfo - maps slot names to IDs and textures
static int L_GetInventorySlotInfo(lua_State* L)
{
    const char* slotName = luaL_optstring(L, 1, "");
    // Quick lookup using first char + length for common slots
    int slotId = 0;
    const char* tex = "Interface\\PaperDoll\\UI-PaperDoll-Slot-Chest";

    if (strcmp(slotName, "HeadSlot") == 0) { slotId = 1; tex = "Interface\\PaperDoll\\UI-PaperDoll-Slot-Head"; }
    else if (strcmp(slotName, "NeckSlot") == 0) { slotId = 2; tex = "Interface\\PaperDoll\\UI-PaperDoll-Slot-Neck"; }
    else if (strcmp(slotName, "ShoulderSlot") == 0) { slotId = 3; tex = "Interface\\PaperDoll\\UI-PaperDoll-Slot-Shoulder"; }
    else if (strcmp(slotName, "ShirtSlot") == 0) { slotId = 4; tex = "Interface\\PaperDoll\\UI-PaperDoll-Slot-Shirt"; }
    else if (strcmp(slotName, "ChestSlot") == 0) { slotId = 5; tex = "Interface\\PaperDoll\\UI-PaperDoll-Slot-Chest"; }
    else if (strcmp(slotName, "WaistSlot") == 0) { slotId = 6; tex = "Interface\\PaperDoll\\UI-PaperDoll-Slot-Waist"; }
    else if (strcmp(slotName, "LegsSlot") == 0) { slotId = 7; tex = "Interface\\PaperDoll\\UI-PaperDoll-Slot-Legs"; }
    else if (strcmp(slotName, "FeetSlot") == 0) { slotId = 8; tex = "Interface\\PaperDoll\\UI-PaperDoll-Slot-Feet"; }
    else if (strcmp(slotName, "WristSlot") == 0) { slotId = 9; tex = "Interface\\PaperDoll\\UI-PaperDoll-Slot-Wrists"; }
    else if (strcmp(slotName, "HandsSlot") == 0) { slotId = 10; tex = "Interface\\PaperDoll\\UI-PaperDoll-Slot-Hands"; }
    else if (strcmp(slotName, "Finger0Slot") == 0) { slotId = 11; tex = "Interface\\PaperDoll\\UI-PaperDoll-Slot-Finger"; }
    else if (strcmp(slotName, "Finger1Slot") == 0) { slotId = 12; tex = "Interface\\PaperDoll\\UI-PaperDoll-Slot-Finger"; }
    else if (strcmp(slotName, "Trinket0Slot") == 0) { slotId = 13; tex = "Interface\\PaperDoll\\UI-PaperDoll-Slot-Trinket"; }
    else if (strcmp(slotName, "Trinket1Slot") == 0) { slotId = 14; tex = "Interface\\PaperDoll\\UI-PaperDoll-Slot-Trinket"; }
    else if (strcmp(slotName, "BackSlot") == 0) { slotId = 15; tex = "Interface\\PaperDoll\\UI-PaperDoll-Slot-Chest"; }
    else if (strcmp(slotName, "MainHandSlot") == 0) { slotId = 16; tex = "Interface\\PaperDoll\\UI-PaperDoll-Slot-MainHand"; }
    else if (strcmp(slotName, "SecondaryHandSlot") == 0) { slotId = 17; tex = "Interface\\PaperDoll\\UI-PaperDoll-Slot-SecondaryHand"; }
    else if (strcmp(slotName, "RangedSlot") == 0) { slotId = 18; tex = "Interface\\PaperDoll\\UI-PaperDoll-Slot-Ranged"; }
    else if (strcmp(slotName, "TabardSlot") == 0) { slotId = 19; tex = "Interface\\PaperDoll\\UI-PaperDoll-Slot-Tabard"; }
    else if (strcmp(slotName, "AmmoSlot") == 0) { slotId = 0; tex = "Interface\\PaperDoll\\UI-PaperDoll-Slot-Ammo"; }
    else if (strncmp(slotName, "Bag", 3) == 0) { slotId = (FString(UTF8_TO_TCHAR(slotName)).EndsWith(TEXT("Slot"))?20:67) + (slotName[3] - '0'); tex = "Interface\\PaperDoll\\UI-PaperDoll-Slot-Bag"; }

    lua_pushnumber(L, slotId);
    lua_pushstring(L, tex);
    return 2;
}

// Also fix GetClassInfo — can't use struct inside lambda due to macro expansion
static int L_GetClassInfo(lua_State* L)
{
    int classIndex = static_cast<int>(luaL_optnumber(L, 1, 1));
    static const char* classNames[] = {"Warrior","Paladin","Hunter","Rogue","Priest","Death Knight","Shaman","Mage","Warlock","Druid"};
    static const char* classFiles[] = {"WARRIOR","PALADIN","HUNTER","ROGUE","PRIEST","DEATHKNIGHT","SHAMAN","MAGE","WARLOCK","DRUID"};
    int idx = FMath::Clamp(classIndex - 1, 0, 9);
    lua_pushstring(L, classNames[idx]);
    lua_pushstring(L, classFiles[idx]);
    lua_pushnumber(L, classIndex);
    return 3;
}

static int L_UnitXP(lua_State* L)
{
    const char* UnitId = luaL_checkstring(L, 1);
    if (!UnitId || FString(UnitId) != TEXT("player"))
    {
        lua_pushnumber(L, 0);
        return 1;
    }

    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    if (Ctx && Ctx->EntityManager)
    {
        FWowPlayerEntity* Player = Ctx->EntityManager->GetLocalPlayer();
        if (Player)
        {
            lua_pushnumber(L, static_cast<lua_Number>(Player->GetXp()));
            return 1;
        }
    }

    lua_pushnumber(L, 0);
    return 1;
}

static int L_UnitXPMax(lua_State* L)
{
    const char* UnitId = luaL_checkstring(L, 1);
    if (!UnitId || FString(UnitId) != TEXT("player"))
    {
        lua_pushnumber(L, 1000);
        return 1;
    }

    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    if (Ctx && Ctx->EntityManager)
    {
        FWowPlayerEntity* Player = Ctx->EntityManager->GetLocalPlayer();
        if (Player)
        {
            lua_pushnumber(L, static_cast<lua_Number>(Player->GetNextLevelXp()));
            return 1;
        }
    }

    lua_pushnumber(L, 1000);
    return 1;
}

static int L_GetXPExhaustion(lua_State* L)
{
    const auto* Context = WowLuaApi::GetContext(L);
    const auto* Player = Context && Context->EntityManager ? Context->EntityManager->GetLocalPlayer() : nullptr;
    const auto* Rested = FDbcStore::Get().RestState(1);
    if (Player && Player->GetFieldByte(PlayerField::BYTES_2,3)==1 && Rested)
        lua_pushnumber(L, Player->GetField(PlayerField::REST_STATE_EXPERIENCE) * lua_Number(Rested->Factor));
    else
        lua_pushnil(L);
    return 1;
}

static int L_GetRestState(lua_State* L)
{
    const auto* Context = WowLuaApi::GetContext(L);
    const auto* Player = Context && Context->EntityManager ? Context->EntityManager->GetLocalPlayer() : nullptr;
    // Our FrameXML can enter the world before the initial player fields arrive.
    // Use the unbonused DBC row until the server supplies the actual state.
    const uint8 ServerState = Player ? Player->GetFieldByte(PlayerField::BYTES_2,3) : 0;
    const uint8 Id = ServerState ? ServerState : 2;
    if (const auto* State = FDbcStore::Get().RestState(Id))
    {
        lua_pushinteger(L, Id);
        lua_pushstring(L, TCHAR_TO_UTF8(*State->Name));
        lua_pushnumber(L, State->Factor);
    }
    else
    {
        lua_pushnil(L);
        lua_pushnil(L);
        lua_pushnil(L);
    }
    return 3;
}

static int L_BNGetNumFriends(lua_State* L)
{
    // BNGetNumFriends() → numBNetTotal, numBNetOnline, numWoWTotal, numWoWOnline
    // Return 4 values to ensure numWoWOnline is not nil
    lua_pushnumber(L, 0); // numBNetTotal
    lua_pushnumber(L, 0); // numBNetOnline
    lua_pushnumber(L, 0); // numWoWTotal
    lua_pushnumber(L, 0); // numWoWOnline
    return 4;
}

static int L_FillLocalizedClassList(lua_State* L)
{
    if (!lua_istable(L, 1)) return 0;
    const char* keys[] = {"WARRIOR","PALADIN","HUNTER","ROGUE","PRIEST","DEATHKNIGHT","SHAMAN","MAGE","WARLOCK","DRUID"};
    const char* vals[] = {"Warrior","Paladin","Hunter","Rogue","Priest","Death Knight","Shaman","Mage","Warlock","Druid"};
    for (int i = 0; i < 10; i++)
    {
        lua_pushstring(L, vals[i]);
        lua_setfield(L, 1, keys[i]);
    }
    return 0;
}

// ─── Combat Stats Functions ─────────────────────────────────────────────────────

static int L_GetCritChance(lua_State* L)
{
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    if (Ctx && Ctx->EntityManager)
    {
        FWowPlayerEntity* Player = Ctx->EntityManager->GetLocalPlayer();
        if (Player)
        {
            // Try to get from combat rating first
            int32 CritRating = Player->GetCombatRating(WowCombatRating::CRIT_MELEE);
            if (CritRating > 0)
            {
                // Convert rating to percentage (approximate conversion for level 80)
                float CritPercent = CritRating / 45.91f; // 45.91 rating = 1% crit at level 80
                lua_pushnumber(L, CritPercent);
            }
            else
            {
                // Fallback: calculate from agility (approximate)
                int32 Agility = Player->GetAgility();
                float CritPercent = FMath::Max(0.0f, Agility / 52.0f + 5.0f); // Base 5% + agility bonus
                lua_pushnumber(L, CritPercent);
            }
            return 1;
        }
    }
    lua_pushnumber(L, 5.0); // Default 5% crit
    return 1;
}

static int L_GetRangedCritChance(lua_State* L)
{
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    if (Ctx && Ctx->EntityManager)
    {
        FWowPlayerEntity* Player = Ctx->EntityManager->GetLocalPlayer();
        if (Player)
        {
            // Try to get from combat rating first
            int32 CritRating = Player->GetCombatRating(WowCombatRating::CRIT_RANGED);
            if (CritRating > 0)
            {
                float CritPercent = CritRating / 45.91f;
                lua_pushnumber(L, CritPercent);
            }
            else
            {
                // Fallback: calculate from agility
                int32 Agility = Player->GetAgility();
                float CritPercent = FMath::Max(0.0f, Agility / 52.0f + 5.0f);
                lua_pushnumber(L, CritPercent);
            }
            return 1;
        }
    }
    lua_pushnumber(L, 5.0); // Default 5% crit
    return 1;
}

static int L_GetSpellCritChance(lua_State* L)
{
    int32 School = static_cast<int32>(luaL_optnumber(L, 1, WowSpellSchool::PHYSICAL));

    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    if (Ctx && Ctx->EntityManager)
    {
        FWowPlayerEntity* Player = Ctx->EntityManager->GetLocalPlayer();
        if (Player)
        {
            // Try to get from combat rating first
            int32 CritRating = Player->GetCombatRating(WowCombatRating::CRIT_SPELL);
            if (CritRating > 0)
            {
                float CritPercent = CritRating / 45.91f;
                lua_pushnumber(L, CritPercent);
            }
            else
            {
                // Fallback: calculate from intellect
                int32 Intellect = Player->GetIntellect();
                float CritPercent = FMath::Max(0.0f, Intellect / 166.67f + 1.0f); // Base 1% + intellect bonus
                lua_pushnumber(L, CritPercent);
            }
            return 1;
        }
    }
    lua_pushnumber(L, 1.0); // Default 1% spell crit
    return 1;
}

static int L_GetDodgeChance(lua_State* L)
{
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    if (Ctx && Ctx->EntityManager)
    {
        FWowPlayerEntity* Player = Ctx->EntityManager->GetLocalPlayer();
        if (Player)
        {
            int32 DodgeRating = Player->GetCombatRating(WowCombatRating::DODGE);
            if (DodgeRating > 0)
            {
                float DodgePercent = DodgeRating / 45.25f; // 45.25 rating = 1% dodge at level 80
                lua_pushnumber(L, DodgePercent);
            }
            else
            {
                // Fallback: calculate from agility
                int32 Agility = Player->GetAgility();
                float DodgePercent = FMath::Max(0.0f, Agility / 52.0f + 5.0f); // Base 5% + agility bonus
                lua_pushnumber(L, DodgePercent);
            }
            return 1;
        }
    }
    lua_pushnumber(L, 5.0); // Default 5% dodge
    return 1;
}

static int L_GetParryChance(lua_State* L)
{
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    if (Ctx && Ctx->EntityManager)
    {
        FWowPlayerEntity* Player = Ctx->EntityManager->GetLocalPlayer();
        if (Player)
        {
            int32 ParryRating = Player->GetCombatRating(WowCombatRating::PARRY);
            if (ParryRating > 0)
            {
                float ParryPercent = ParryRating / 45.25f;
                lua_pushnumber(L, ParryPercent);
            }
            else
            {
                // Base parry chance varies by class, default to 5%
                lua_pushnumber(L, 5.0);
            }
            return 1;
        }
    }
    lua_pushnumber(L, 5.0); // Default 5% parry
    return 1;
}

static int L_GetBlockChance(lua_State* L)
{
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    if (Ctx && Ctx->EntityManager)
    {
        FWowPlayerEntity* Player = Ctx->EntityManager->GetLocalPlayer();
        if (Player)
        {
            // Check if player has a shield equipped in off-hand slot
            uint64 OffhandGuid = Player->GetEquipmentItemGuid(PlayerField::EQUIPMENT_SLOT_OFFHAND);
            bool HasShield = (OffhandGuid != 0); // If there's an item in off-hand, assume it could be a shield

            if (HasShield)
            {
                int32 BlockRating = Player->GetCombatRating(WowCombatRating::BLOCK);
                if (BlockRating > 0)
                {
                    float BlockPercent = BlockRating / 20.0f + 5.0f; // Base 5% + rating
                    lua_pushnumber(L, BlockPercent);
                }
                else
                {
                    lua_pushnumber(L, 5.0); // Base 5% for shield users
                }
            }
            else
            {
                lua_pushnumber(L, 0.0); // No shield = no block
            }
            return 1;
        }
    }
    lua_pushnumber(L, 0.0); // Default 0% block
    return 1;
}

static int L_GetSpellBonusDamage(lua_State* L)
{
    int32 School = static_cast<int32>(luaL_optnumber(L, 1, WowSpellSchool::PHYSICAL));

    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    if (Ctx && Ctx->EntityManager)
    {
        FWowPlayerEntity* Player = Ctx->EntityManager->GetLocalPlayer();
        if (Player)
        {
            // TODO: Get spell power from player fields when available
            // For now, calculate from intellect
            int32 Intellect = Player->GetIntellect();
            int32 SpellPower = Intellect; // Simplified: 1 int = 1 spell power
            lua_pushnumber(L, SpellPower);
            return 1;
        }
    }
    lua_pushnumber(L, 0); // Default 0 spell power
    return 1;
}

static int L_GetSpellBonusHealing(lua_State* L)
{
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    if (Ctx && Ctx->EntityManager)
    {
        FWowPlayerEntity* Player = Ctx->EntityManager->GetLocalPlayer();
        if (Player)
        {
            // TODO: Get healing power from player fields when available
            // For now, calculate from intellect and spirit
            int32 Intellect = Player->GetIntellect();
            int32 Spirit = Player->GetSpirit();
            int32 HealingPower = Intellect + Spirit / 2; // Simplified calculation
            lua_pushnumber(L, HealingPower);
            return 1;
        }
    }
    lua_pushnumber(L, 0); // Default 0 healing power
    return 1;
}

static int L_GetManaRegen(lua_State* L)
{
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    if (Ctx && Ctx->EntityManager)
    {
        FWowPlayerEntity* Player = Ctx->EntityManager->GetLocalPlayer();
        if (Player)
        {
            // Calculate mana regen from spirit (simplified)
            int32 Spirit = Player->GetSpirit();
            int32 Level = Player->GetLevel();

            // Base mana regen calculation (approximate)
            float BaseRegen = Spirit / 4.0f + Level / 2.0f;
            float CastingRegen = BaseRegen * 0.3f; // 30% while casting

            lua_pushnumber(L, BaseRegen);   // base regen
            lua_pushnumber(L, CastingRegen); // casting regen
            return 2;
        }
    }
    lua_pushnumber(L, 0); // base regen
    lua_pushnumber(L, 0); // casting regen
    return 2;
}

static int L_GetExpertise(lua_State* L)
{
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    if (Ctx && Ctx->EntityManager)
    {
        FWowPlayerEntity* Player = Ctx->EntityManager->GetLocalPlayer();
        if (Player)
        {
            int32 ExpertiseRating = Player->GetCombatRating(WowCombatRating::EXPERTISE);
            float Expertise = ExpertiseRating / 8.2f; // 8.2 rating = 1 expertise at level 80

            lua_pushnumber(L, Expertise); // main hand
            lua_pushnumber(L, Expertise); // off hand (same for now)
            return 2;
        }
    }
    lua_pushnumber(L, 0); // main hand
    lua_pushnumber(L, 0); // off hand
    return 2;
}

static int L_GetHaste(lua_State* L)
{
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    if (Ctx && Ctx->EntityManager)
    {
        FWowPlayerEntity* Player = Ctx->EntityManager->GetLocalPlayer();
        if (Player)
        {
            int32 HasteRating = Player->GetCombatRating(WowCombatRating::HASTE);
            float HastePercent = HasteRating / 32.78f; // 32.78 rating = 1% haste at level 80
            lua_pushnumber(L, HastePercent);
            return 1;
        }
    }
    lua_pushnumber(L, 0.0); // Default 0% haste
    return 1;
}

static int L_ToggleSpellBook(lua_State* L)
{
    FWowLuaContext* Ctx = WowLuaApi::GetContext(L);
    if (!Ctx || !Ctx->FrameManager) return 0;

    // Find the SpellBookFrame
    int64 SpellBookHandle = Ctx->FrameManager->FindFrame(TEXT("SpellBookFrame"));
    if (SpellBookHandle < 0)
    {
        UE_LOG(LogWowLuaStub, Warning, TEXT("ToggleSpellBook: SpellBookFrame not found"));
        return 0;
    }

    // Toggle visibility: if shown, hide it; if hidden, show it
    bool bIsVisible = Ctx->FrameManager->IsFrameVisible(SpellBookHandle);
    Ctx->FrameManager->SetFrameVisible(SpellBookHandle, !bIsVisible);

    UE_LOG(LogWowLuaStub, Log, TEXT("ToggleSpellBook: %s SpellBookFrame"),
        bIsVisible ? TEXT("Hiding") : TEXT("Showing"));

    return 0;
}

// ─── Registration ───────────────────────────────────────────────────────────────

void WowLuaApi::RegisterStubs(lua_State* L)
{
    lua_register(L,"IsInventoryItemLocked",[](lua_State* State)->int { lua_pushboolean(State,false); return 1; });
    lua_register(L,"GetRepairAllCost",[](lua_State* State)->int { lua_pushnumber(State,0); lua_pushboolean(State,false); return 2; });
    lua_register(L, "PartialPlayTime", [](lua_State* State) -> int { lua_pushboolean(State, false); return 1; });
    lua_register(L, "NoPlayTime", [](lua_State* State) -> int { lua_pushboolean(State, false); return 1; });
    lua_register(L, "UnitIsVisible", [](lua_State* State) -> int {const auto* C=WowLuaApi::GetContext(State); lua_pushboolean(State,C && C->EntityManager && C->EntityManager->Find(ResolveUnitGuid(State))); return 1;});
    lua_register(L, "UnitGroupRolesAssigned", [](lua_State* State) -> int {
        lua_pushboolean(State, false); lua_pushboolean(State, false); lua_pushboolean(State, false); return 3;
    });
    // Instance / group
    lua_register(L, "IsInInstance", L_IsInInstance);
    lua_register(L, "GetNumPartyMembers", L_GetNumPartyMembers);
    lua_register(L, "GetNumRaidMembers", L_GetNumRaidMembers);
    lua_register(L, "IsInGuild", L_IsInGuild);
    lua_register(L, "GetMoney", L_GetMoney);
    lua_register(L, "InCombatLockdown", L_InCombatLockdown);
    lua_register(L, "IsResting", L_IsResting);
    lua_register(L, "NotWhileDeadError", [](lua_State* S) -> int
    {
        const auto* C = WowLuaApi::GetContext(S);
        if (C && C->EventSystem)
        {
            const FString Text = C->EventSystem->ResolveText(TEXT("ERR_PLAYER_DEAD"));
            if (!Text.IsEmpty()) C->EventSystem->FireEvent(TEXT("UI_ERROR_MESSAGE"), {Text});
        }
        return 0;
    });
    lua_register(L, "IsMounted", L_IsMounted);
    lua_register(L, "Dismount", L_Dismount);
    lua_register(L, "FollowUnit", L_FollowUnit);
    lua_register(L, "IsFlying", L_IsFlying);
    lua_register(L, "IsSwimming", L_IsSwimming);
    lua_register(L, "GetUnitSpeed", L_GetUnitSpeed);
    lua_register(L, "IsFalling", L_IsFalling);
    lua_register(L, "IsStealthed", L_IsStealthed);
    lua_register(L, "GetPlayerMapPosition", L_GetPlayerMapPosition);

    // Unit API
    lua_register(L, "UnitName", L_UnitName);
    lua_register(L, "GetUnitName", L_GetUnitName);
    lua_register(L, "UnitLevel", L_UnitLevel);
    lua_register(L, "UnitHealth", L_UnitHealth);
    lua_register(L, "UnitHealthMax", L_UnitHealthMax);
    lua_register(L, "UnitPower", L_UnitPower);
    lua_register(L, "UnitPowerMax", L_UnitPowerMax);
    lua_register(L, "UnitMana", L_UnitPower);        // WoW 3.3.5 alias
    lua_register(L, "UnitManaMax", L_UnitPowerMax);   // WoW 3.3.5 alias
    lua_register(L, "UnitPowerType", L_UnitPowerType);
    lua_register(L, "UnitClass", L_UnitClass);
    lua_register(L, "UnitClassBase", L_UnitClass);
    lua_register(L, "UnitRace", L_UnitRace);
    lua_register(L, "UnitIsDead", L_UnitIsDead);
    lua_register(L, "UnitIsDeadOrGhost", L_UnitIsDeadOrGhost);
    lua_register(L, "UnitIsPlayer", L_UnitIsPlayer);
    lua_register(L, "UnitIsFriend", L_UnitIsFriend);
    lua_register(L, "UnitIsEnemy", L_UnitIsEnemy);
    lua_register(L, "UnitAffectingCombat", L_UnitAffectingCombat);
    lua_register(L, "SitStandOrDescendStart", [](lua_State* S) -> int {
        auto* C = WowLuaApi::GetContext(S);
        if (C && C->ConnectionManager) C->ConnectionManager->OnStanceInput.ExecuteIfBound(true);
        return 0;
    });
    lua_register(L, "DescendStop", [](lua_State* S) -> int {
        auto* C = WowLuaApi::GetContext(S);
        if (C && C->ConnectionManager) C->ConnectionManager->OnStanceInput.ExecuteIfBound(false);
        return 0;
    });

    // Tapped/tagged unit checks (for grey health bars on tapped mobs)
    lua_register(L, "UnitIsTapped", [](lua_State* L2) -> int {
        FWowEntity* Entity = ResolveUnit(L2);
        if (Entity)
        {
            uint32 DynFlags = Entity->GetField(UnitField::DYNAMIC_FLAGS);
            lua_pushboolean(L2, (DynFlags & 0x0004) != 0 ? 1 : 0); // UNIT_DYNFLAG_TAPPED
        }
        else
            lua_pushboolean(L2, 0);
        return 1;
    });
    lua_register(L, "UnitIsTappedByPlayer", [](lua_State* L2) -> int {
        FWowEntity* Entity = ResolveUnit(L2);
        if (Entity)
        {
            uint32 DynFlags = Entity->GetField(UnitField::DYNAMIC_FLAGS);
            lua_pushboolean(L2, (DynFlags & 0x0008) != 0 ? 1 : 0); // UNIT_DYNFLAG_TAPPED_BY_PLAYER
        }
        else
            lua_pushboolean(L2, 0);
        return 1;
    });
    lua_register(L, "UnitIsTappedByAllThreatList", [](lua_State* L2) -> int {
        lua_pushboolean(L2, 0); return 1;
    });

    lua_register(L, "UnitSelectionColor", [](lua_State* L2) -> int {
        const auto Color=WowLuaApi::UnitSelectionColor(WowLuaApi::GetContext(L2),ResolveUnit(L2));
        lua_pushnumber(L2,Color.R); lua_pushnumber(L2,Color.G); lua_pushnumber(L2,Color.B); lua_pushnumber(L2,Color.A); return 4;
    });

    // The Wrath client does not provide a countdown to full rest.
    lua_register(L, "GetTimeToWellRested", [](lua_State* S) -> int { lua_pushnil(S); return 1; });

    lua_register(L, "UnitBuff", L_UnitBuff);
    lua_register(L, "UnitDebuff", L_UnitDebuff);
    lua_register(L, "UnitAura", L_UnitAura);
    lua_register(L,"UnitPVPName",[](lua_State* S)->int { const int32 Count=L_UnitName(S); if(Count>1) lua_pop(S,Count-1); return 1; });
    lua_register(L,"UnitResistance",[](lua_State* S)->int {
        const auto* Unit=ResolveUnit(S); const int32 School=luaL_checkinteger(S,2);
        const int32 Total=Unit && School>=0 && School<7?Unit->GetField(UnitField::RESISTANCES+School):0;
        lua_pushinteger(S,Total); lua_pushinteger(S,Total); lua_pushinteger(S,0); lua_pushinteger(S,0); return 4;
    });
    lua_register(L, "UnitExists", L_UnitExists);
    lua_register(L, "UnitGUID", L_UnitGUID);
    lua_register(L, "UnitStat", L_UnitStat);
    lua_register(L, "UnitAttackPower", L_UnitAttackPower);
    lua_register(L, "UnitRangedAttackPower", L_UnitRangedAttackPower);
    lua_register(L, "UnitXP", L_UnitXP);
    lua_register(L, "UnitXPMax", L_UnitXPMax);
    lua_register(L, "GetXPExhaustion", L_GetXPExhaustion);
    lua_register(L, "GetRestState", L_GetRestState);

    // Locale / client
    lua_register(L, "GetLocale", L_GetLocale);
    lua_register(L, "GetBuildInfo", L_GetBuildInfo);
    lua_register(L, "GetRealmName", L_GetRealmName);
    lua_register(L, "GetServerTime", L_GetServerTime);
    lua_register(L, "GetGameTime", L_GetGameTime);
    lua_register(L, "RequestTimePlayed", [](lua_State* S) -> int
    {
        const auto* C = WowLuaApi::GetContext(S);
        if (C && C->ConnectionManager) C->ConnectionManager->RequestPlayedTime(true);
        return 0;
    });

    // Screen
    lua_register(L, "GetScreenWidth", L_GetScreenWidth);
    lua_register(L, "GetScreenHeight", L_GetScreenHeight);

    // Chat
    lua_register(L, "SendChatMessage", L_SendChatMessage);
    lua_register(L, "DoEmote", L_DoEmote);
    lua_register(L, "GetNumLanguages", L_GetNumLanguages);
    lua_register(L, "GetDefaultLanguage", L_GetDefaultLanguage);
    lua_register(L, "GetLanguageByIndex", L_GetLanguageByIndex);

    // Action bar
    lua_register(L, "HasAction", L_HasAction);
    lua_register(L, "GetActionInfo", L_GetActionInfo);
    lua_register(L, "GetActionTexture", L_GetActionTexture);
    lua_register(L, "GetActionCount", L_GetActionCount);
    lua_register(L, "GetActionCooldown", L_GetActionCooldown);
    lua_register(L, "PickupAction", L_PickupAction);
    lua_register(L, "PlaceAction", L_PlaceAction);
    lua_register(L, "IsCurrentAction", L_IsCurrentAction);
    lua_register(L, "IsUsableAction", L_IsUsableAction);
    lua_register(L, "IsAttackAction", L_IsAttackAction);
    lua_register(L, "IsActionInRange", L_IsActionInRange);
    lua_register(L, "_IdleWowMacroActionInRange", L_MacroActionInRange);
    lua_register(L, "GetBonusBarOffset", L_GetBonusBarOffset);
    lua_register(L, "GetCurrentActionBarPage", L_GetCurrentActionBarPage);
    lua_register(L, "GetActionBarPage", L_GetCurrentActionBarPage); // WoW 3.3.5 alias
    lua_register(L, "ChangeActionBarPage", L_ChangeActionBarPage);
    lua_register(L, "UseAction", L_UseAction);
    lua_register(L, "PetHasActionBar", L_PetHasActionBar);
    lua_register(L, "GetPetActionsUsable", L_GetPetActionsUsable);
    lua_register(L, "GetPetActionInfo", L_GetPetActionInfo);
    lua_register(L, "GetPetActionTexture", L_GetPetActionTexture);
    lua_register(L, "GetPetActionCooldown", L_GetPetActionCooldown);
    lua_register(L, "GetPetActionSlotUsable", L_GetPetActionSlotUsable);
    lua_register(L, "IsPetAttackAction", L_IsPetAttackAction);
    lua_register(L, "PetAttack", L_PetAttack);
    lua_register(L, "PetFollow", [](lua_State* S) -> int { return SendPetControl(S, WowPetActionType::COMMAND, WowPetCommand::FOLLOW); });
    lua_register(L, "PetWait", [](lua_State* S) -> int { return SendPetControl(S, WowPetActionType::COMMAND, WowPetCommand::STAY); });
    lua_register(L, "PetAggressiveMode", [](lua_State* S) -> int { return SendPetControl(S, WowPetActionType::REACTION, WowPetReactState::AGGRESSIVE); });
    lua_register(L, "PetDefensiveMode", [](lua_State* S) -> int { return SendPetControl(S, WowPetActionType::REACTION, WowPetReactState::DEFENSIVE); });
    lua_register(L, "PetPassiveMode", [](lua_State* S) -> int { return SendPetControl(S, WowPetActionType::REACTION, WowPetReactState::PASSIVE); });
    lua_register(L, "CastPetAction", L_CastPetAction);
    lua_register(L, "TogglePetAutocast", L_TogglePetAutocast);
    lua_register(L, "PickupPetAction", L_PickupPetAction);

    // Spell
    lua_register(L, "PickupSpell", L_PickupSpell);
    lua_register(L, "GetSpellCooldown", L_GetSpellCooldown);
    lua_register(L, "GetSpellTexture", L_GetSpellTexture);
    lua_register(L, "GetNumSpellTabs", L_GetNumSpellTabs);
    lua_register(L, "GetSpellTabInfo", L_GetSpellTabInfo);
    lua_register(L, "IsSpellInRange", L_IsSpellInRange);
    lua_register(L, "GetSpellBookItemInfo", L_GetSpellBookItemInfo);
    lua_register(L, "CastSpellByName", L_CastSpellByName);
    lua_register(L, "CastSpellByID", L_CastSpellByID);

    // Item/Inventory
    lua_register(L, "GetItemInfo", L_GetItemInfo);
    lua_register(L, "GetItemCount", L_GetItemCount);
    lua_register(L, "GetItemIcon", L_GetItemIcon);
    lua_register(L, "GetContainerItemInfo", L_GetContainerItemInfo);
    lua_register(L, "GetContainerItemLink", L_GetContainerItemLink);
    lua_register(L, "GetContainerNumSlots", L_GetContainerNumSlots);
    lua_register(L, "GetBagName", L_GetBagName);
    lua_register(L, "GetContainerFreeSlots", L_GetContainerFreeSlots);
    lua_register(L, "GetInventoryItemLink", L_GetInventoryItemLink);
    lua_register(L, "GetInventoryItemTexture", L_GetInventoryItemTexture);
    lua_register(L, "GetInventorySlotInfo", L_GetInventorySlotInfo);

    // Target
    lua_register(L, "TargetUnit", L_TargetUnit);
    lua_register(L, "ClearTarget", L_ClearTarget);
    lua_register(L, "TargetLastTarget", TargetFromHistory<&UWowConnectionManager::FSelectionHistory::Previous>);
    lua_register(L, "TargetLastEnemy", TargetFromHistory<&UWowConnectionManager::FSelectionHistory::LastEnemy>);
    lua_register(L, "TargetLastFriend", TargetFromHistory<&UWowConnectionManager::FSelectionHistory::LastFriend>);
    lua_register(L, "AssistUnit", L_AssistUnit);

    // Combat
    lua_register(L, "AttackTarget", L_AttackTarget);
    lua_register(L, "StopAttack", L_StopAttack);

    // Social
    lua_register(L, "GetNumGuildMembers", L_GetNumGuildMembers);
    lua_register(L, "GetGuildRosterInfo", L_GetGuildRosterInfo);
    lua_register(L, "GetGuildInfo", L_GetGuildInfo);

    // Quest
    lua_register(L, "GetNumQuestLogEntries", L_GetNumQuestLogEntries);
    lua_register(L, "GetQuestLogTitle", L_GetQuestLogTitle);
    lua_register(L, "GetQuestLogQuestText", L_GetQuestLogQuestText);
    lua_register(L, "SelectQuestLogEntry", L_SelectQuestLogEntry);
    lua_register(L, "IsQuestComplete", L_IsQuestComplete);

    // CVar
    lua_register(L, "SetCVar", L_SetCVar);
    lua_register(L, "GetCVar", L_GetCVar);
    lua_register(L, "GetCVarBool", L_GetCVarBool);
    lua_register(L, "RegisterForSaveVariables", L_RegisterForSaveVariables);

    // Sound/UI
    lua_register(L, "PlaySound", L_PlaySound);
    lua_register(L, "PlaySoundFile", L_PlaySoundFile);
    lua_register(L, "StopMusic", L_StopMusic);
    lua_register(L, "SetPortraitTexture", L_SetPortraitTexture);
    lua_register(L, "SetPortraitToTexture", L_SetPortraitToTexture);
    lua_register(L, "GetMoneyString", L_GetMoneyString);
    lua_register(L, "GetCoinTextureString", L_GetCoinTextureString);
    lua_register(L, "GetCoinIcon", L_GetCoinIcon);
    lua_register(L, "BreakUpLargeNumbers", L_BreakUpLargeNumbers);

    // Misc
    lua_register(L, "IsLoggedIn", L_IsLoggedIn);
    lua_register(L, "GetFramerate", L_GetFramerate);
    // Addon and binding API
    lua_register(L, "GetAddOnInfo", L_GetAddOnInfo);
    lua_register(L, "UpdateAddOnMemoryUsage", L_UpdateAddOnMemoryUsage);
    lua_register(L, "GetAddOnMemoryUsage", L_GetAddOnMemoryUsage);
    lua_register(L, "GetNumAddOns", L_GetNumAddOns);
    lua_register(L, "IsAddOnLoaded", L_IsAddOnLoaded);
    lua_register(L, "EnableAddOn", [](lua_State* S) { return SetAddonEnabled(S, true); });
    lua_register(L, "DisableAddOn", [](lua_State* S) { return SetAddonEnabled(S, false); });
    lua_register(L, "EnableAllAddOns", [](lua_State* S) { return SetAllAddonsEnabled(S, true); });
    lua_register(L, "DisableAllAddOns", [](lua_State* S) { return SetAllAddonsEnabled(S, false); });
    lua_register(L, "LoadAddOn", L_LoadAddOn);
    lua_register(L, "GetNumBindings", L_GetNumBindings);
    lua_register(L, "GetBinding", L_GetBinding);
    lua_register(L, "GetBindingKey", L_GetBindingKey);
    lua_register(L, "GetBindingAction", L_GetBindingAction);
    lua_register(L, "SetBinding", L_SetBinding);
    lua_register(L, "SaveBindings", L_SaveBindings);

    // Shapeshift forms - temporarily disabled due to compilation issues
    // lua_register(L, "GetNumShapeshiftForms", L_GetNumShapeshiftForms);
    // lua_register(L, "GetShapeshiftFormInfo", L_GetShapeshiftFormInfo);

    // Map functions
    lua_register(L, "GetZoneText", L_GetRealZoneText);       // WoW 3.3.5: GetZoneText used by MainMenuBar
    lua_register(L, "GetRealZoneText", L_GetRealZoneText);
    lua_register(L, "GetSubZoneText", L_GetSubZoneText);
    lua_register(L, "GetMinimapZoneText", L_GetMinimapZoneText);
    lua_register(L, "GetZonePVPInfo", L_GetZonePVPInfo);

    // Talent functions - temporarily disabled due to compilation issues
    // lua_register(L, "GetNumTalentTabs", L_GetNumTalentTabs);
    lua_register(L, "GetTalentTabInfo", L_GetTalentTabInfo);
    lua_register(L, "GetNumTalents", L_GetNumTalents);
    lua_register(L, "GetTalentInfo", L_GetTalentInfo);

    // Set CURRENT_ACTIONBAR_PAGE global
    lua_pushnumber(L, 1);
    lua_setglobal(L, "CURRENT_ACTIONBAR_PAGE");

    // ── Critical missing stubs (from FrameXML error log) ──

    // Platform detection
    lua_register(L, "IsMacClient", [](lua_State* L2) -> int {
lua_pushboolean(L2, PLATFORM_MAC);
        return 1;
    });
    lua_register(L, "IsWindowsClient", [](lua_State* L2) -> int { lua_pushboolean(L2, PLATFORM_WINDOWS); return 1; });
    lua_register(L, "IsLinuxClient", [](lua_State* L2) -> int { lua_pushboolean(L2, 0); return 1; });

    // CVar extended
    lua_register(L, "GetCVarDefault", L_GetCVarDefault);

    // Video/Audio options stubs
    lua_register(L, "GetCurrentMultisampleFormat", [](lua_State* L2) -> int { lua_pushnumber(L2, 1); return 1; });
    lua_register(L, "SetMultisampleFormat", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "IsStereoVideoAvailable", [](lua_State* L2) -> int { lua_pushboolean(L2, 0); return 1; });
    lua_register(L, "Sound_ChatSystem_GetNumOutputDrivers", [](lua_State* L2) -> int { lua_pushnumber(L2, 1); return 1; });
    lua_register(L, "Sound_ChatSystem_GetOutputDriverNameByIndex", [](lua_State* L2) -> int { lua_pushstring(L2, "Default"); return 1; });
    lua_register(L, "GetScreenResolutions", [](lua_State* L2) -> int { lua_pushstring(L2, "1920x1080"); return 1; });
    lua_register(L, "GetCurrentResolution", [](lua_State* L2) -> int { lua_pushnumber(L2, 1); return 1; });
    lua_register(L, "SetScreenResolution", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "GetVideoCaps", [](lua_State* L2) -> int { lua_pushstring(L2, ""); return 1; });

    // FrameXML utility functions (called from OnLoad scripts)
    lua_register(L, "ScrollFrame_OnLoad", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "SmallMoneyFrame_OnLoad", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "MoneyFrame_OnLoad", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "ChatFrame_OnUpdate", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "ChatEdit_OnUpdate", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "MessageFrameScrollButton_OnUpdate", [](lua_State* L2) -> int { return 0; });

    // Input state
    lua_register(L, "IsMouseButtonDown", [](lua_State* L2) -> int {
        if (FSlateApplication::IsInitialized())
        {
            // Check parameter for which button (1=left, 2=right, 3=middle)
            int32 Button = static_cast<int32>(luaL_optnumber(L2, 1, 1));
            TSet<FKey> PressedButtons = FSlateApplication::Get().GetPressedMouseButtons();
            bool IsPressed = false;
            if (Button == 1) IsPressed = PressedButtons.Contains(EKeys::LeftMouseButton);
            else if (Button == 2) IsPressed = PressedButtons.Contains(EKeys::RightMouseButton);
            else if (Button == 3) IsPressed = PressedButtons.Contains(EKeys::MiddleMouseButton);
            lua_pushboolean(L2, IsPressed);
        }
        else
        {
            lua_pushboolean(L2, false);
        }
        return 1;
    });
    lua_register(L, "GetMouseFocus", [](lua_State* L2) -> int {
        const auto* Context = WowLuaApi::GetContext(L2);
        if (Context && Context->FrameManager && Context->EventSystem &&
            Context->EventSystem->PushFrameObject(Context->FrameManager->GetMouseFocusHandle())) return 1;
        lua_pushnil(L2);
        return 1;
    });
    lua_register(L, "GetMousePosition", L_GetCursorPosition);

    // Zone/Map functions — real implementations registered earlier (L_GetRealZoneText etc.)

    // Shapeshift/stance
    lua_register(L, "GetNumShapeshiftForms", [](lua_State* L2) -> int {
        FWowLuaContext* Ctx = WowLuaApi::GetContext(L2);
        if (!Ctx || !Ctx->EntityManager)
        {
            lua_pushnumber(L2, 0);
            return 1;
        }

        FWowPlayerEntity* Player = Ctx->EntityManager->GetLocalPlayer();
        if (!Player)
        {
            lua_pushnumber(L2, 0);
            return 1;
        }

        uint8 ClassId = Player->GetClassId();
        int32 Level = Player->GetLevel();

        switch (ClassId)
        {
        case 1: // Warrior - Battle/Defensive/Berserker stance
            if (Level >= 10) lua_pushnumber(L2, Level >= 30 ? 3 : (Level >= 20 ? 2 : 1));
            else lua_pushnumber(L2, 0);
            break;
        case 11: // Druid - Bear/Aquatic/Cat/Travel/Moonkin/Tree/Flight
            if (Level >= 15)
            {
                int32 Forms = 1; // Bear at 15
                if (Level >= 16) Forms++; // Aquatic at 16
                if (Level >= 20) Forms++; // Cat at 20
                if (Level >= 30) Forms++; // Travel at 30
                if (Level >= 40) Forms++; // Moonkin/Tree available
                if (Level >= 60) Forms++; // Flight form
                lua_pushnumber(L2, Forms);
            }
            else lua_pushnumber(L2, 0);
            break;
        case 9: // Warlock - might have metamorphosis
            lua_pushnumber(L2, Level >= 60 ? 1 : 0);
            break;
        case 6: // Death Knight - might have presence forms
            lua_pushnumber(L2, Level >= 55 ? 3 : 0);
            break;
        default:
            lua_pushnumber(L2, 0);
            break;
        }
        return 1;
    });
    lua_register(L, "GetShapeshiftFormInfo", [](lua_State* L2) -> int {
        lua_pushstring(L2, ""); lua_pushstring(L2, ""); lua_pushboolean(L2, 0); lua_pushboolean(L2, 0);
        return 4;
    });

    // Talent extended
    lua_register(L, "GetNumTalentTabs", [](lua_State* L2) -> int { lua_pushnumber(L2, 3); return 1; });
    lua_register(L, "GetActiveTalentGroup", [](lua_State* L2) -> int { lua_pushnumber(L2, 1); return 1; });
    lua_register(L, "GetNumTalentGroups", [](lua_State* L2) -> int { lua_pushnumber(L2, 1); return 1; });
    lua_register(L, "GetTalentPreviewCount", [](lua_State* L2) -> int { lua_pushnumber(L2, 0); return 1; });

    // Minimap/tracking
    lua_register(L, "GetNumTrackingTypes", [](lua_State* L2) -> int { lua_pushnumber(L2, 0); return 1; });
    lua_register(L, "GetTrackingInfo", [](lua_State* L2) -> int {
        lua_pushstring(L2, ""); lua_pushstring(L2, ""); lua_pushboolean(L2, 0); lua_pushstring(L2, "");
        return 4;
    });
    lua_register(L, "ToggleMinimap", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "GetPlayerFacing", [](lua_State* L2) -> int {
        FWowLuaContext* Ctx = WowLuaApi::GetContext(L2);
        if (!Ctx || !Ctx->EntityManager)
        {
            lua_pushnumber(L2, 0);
            return 1;
        }

        // Get player entity
        FWowEntity* Player = Ctx->EntityManager->Find(Ctx->EntityManager->LocalPlayerGuid);
        if (!Player)
        {
            lua_pushnumber(L2, 0);
            return 1;
        }

        // Return player's facing angle from movement info
        lua_pushnumber(L2, Player->Movement.Orientation);
        return 1;
    });

    // Misc commonly needed
    lua_register(L, "ToggleGameMenu", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "Logout", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "Quit", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "ReloadUI", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "Screenshot", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "SetUIVisibility", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "OpeningCinematic", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "SetCursor", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "ResetCursor", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "ShowCursor", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "HideCursor", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "GetCursorInfo", L_GetCursorInfo);
    lua_register(L, "ClearCursor", L_ClearCursor);
    lua_register(L, "GetItemQualityColor", [](lua_State* L2) -> int {
        // Returns r,g,b,hex for item quality. Simplified: return white for all.
        lua_pushnumber(L2, 1); lua_pushnumber(L2, 1); lua_pushnumber(L2, 1);
        lua_pushstring(L2, "|cffffffff");
        return 4;
    });

    // Chat system functions
    lua_register(L, "ChatFrame_OnLoad", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "ChatEdit_OnLoad", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "ChatEdit_OnUpdate", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "MessageFrameScrollButton_OnLoad", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "HybridScrollFrame_OnLoad", [](lua_State* L2) -> int { return 0; });

    // UI utility functions
    lua_register(L, "PanelTemplates_SetNumTabs", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "PanelTemplates_TabResize", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "PanelTemplates_DisableTab", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "StaticPopup_OnUpdate", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "MoneyInputFrame_SetMode", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "MoneyInputFrame_SetOnValueChangedFunc", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "MultiCastActionButton_OnLoad", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "SetTextStatusBarText", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "MoneyFrame_SetType", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "ScrollFrame_OnScrollRangeChanged", [](lua_State* L2) -> int { return 0; });

    // Unit functions
    lua_register(L, "UnitFactionGroup", [](lua_State* L2) -> int {
        const char* Token=luaL_checkstring(L2,1);
        const uint64 Guid=ResolveUnitGuid(L2);
        const auto* Ctx=WowLuaApi::GetContext(L2);
        const auto* Handler=Ctx && Ctx->ConnectionManager ? &Ctx->ConnectionManager->PacketHandler : nullptr;
        const auto* Unit=Ctx && Ctx->EntityManager ? Ctx->EntityManager->Find(Guid) : nullptr;
        const auto& Dbc=FDbcStore::Get();
        uint32 TemplateId=0;
        if(FCStringAnsi::Stricmp(Token,"player")==0 || !Unit)
        {
            const auto* Identity=Handler ? Handler->PlayerIdentities.Find(Guid) : nullptr;
            const auto* Remote=Handler ? Handler->RemoteGroupMembers.Find(Guid) : nullptr;
            const uint8 RaceId=Unit && Unit->IsPlayer() ? Unit->GetFieldByte(UnitField::BYTES_0,0)
                : Identity ? Identity->Race : Remote ? Remote->Player.GetRaceId() : 0;
            if(const auto* Race=Dbc.ChrRaces().GetById(RaceId)) TemplateId=Race->FactionID;
        }
        else if(Unit->IsUnit())
        {
            TemplateId=Unit->GetField(UnitField::FACTIONTEMPLATE);
        }
        const auto* Template=Dbc.ItemUi().ReactionTemplate(TemplateId);
        constexpr uint32 AllianceMask=2;
        constexpr uint32 HordeMask=4;
        const char* Key=Template && (Template->Group & AllianceMask) ? "Alliance"
            : Template && (Template->Group & HordeMask) ? "Horde" : nullptr;
        if(!Key)
        {
            lua_pushnil(L2);
            lua_pushnil(L2);
            return 2;
        }
        lua_pushstring(L2,Key);
        lua_getglobal(L2,Key[0]=='A' ? "FACTION_ALLIANCE" : "FACTION_HORDE");
        if(!lua_isstring(L2,-1))
        {
            lua_pop(L2,1);
            lua_pushstring(L2,Key);
        }
        return 2;
    });
    lua_register(L, "UnitIsConnected", [](lua_State* L2) -> int {
        FWowLuaContext* Ctx = WowLuaApi::GetContext(L2);
        if (!Ctx || !Ctx->EntityManager)
        {
            lua_pushboolean(L2, 0);
            return 1;
        }

        uint64 UnitGuid = ResolveUnitGuid(L2, 1);
        if (UnitGuid == 0)
        {
            lua_pushboolean(L2, 0);
            return 1;
        }

        const FWowEntity* Entity = Ctx->EntityManager->Find(UnitGuid);
        bool Online=Entity!=nullptr;
        if(Ctx->ConnectionManager)
        {
            const auto& H=Ctx->ConnectionManager->PacketHandler;
            if(const auto* State=H.RemoteGroupMembers.Find(UnitGuid)) Online=(State->Status&1)!=0;
            else for(const auto& Pair:H.RemoteGroupMembers) if(Pair.Value.Pet.Guid==UnitGuid) {Online=(Pair.Value.Status&1)!=0; break;}
        }
        lua_pushboolean(L2,Online);
        return 1;
    });
    lua_register(L, "UnitChannelInfo", [](lua_State* L2) -> int {
        for (int i = 0; i < 8; i++) lua_pushnil(L2);
        return 8;
    });
    lua_register(L, "UnitCreatureType", [](lua_State* L2) -> int {
        const auto* Unit = ResolveUnit(L2,1);
        const auto* Context = WowLuaApi::GetContext(L2);
        const auto* Handler = Context && Context->ConnectionManager ? &Context->ConnectionManager->PacketHandler : nullptr;
        const uint32 Type = Unit && Unit->IsPlayer() ? 7 : Unit && Unit->IsUnit() && Handler ? Handler->CreatureTypes.FindRef(Unit->Entry) : 0;
        const FString* Name = FDbcStore::Get().CreatureTypeName(Type);
        if(Name) lua_pushstring(L2,TCHAR_TO_UTF8(**Name)); else lua_pushnil(L2);
        return 1;
    });
    lua_register(L, "UnitCreatureFamily", [](lua_State* L2) -> int {
        const auto* Unit=ResolveUnit(L2,1);
        const auto* Handler=ActionHandler(L2);
        const uint32 Id=Unit && Unit->IsUnit() && !Unit->IsPlayer() && Handler ? Handler->CreatureFamilies.FindRef(Unit->Entry) : 0;
        const auto* Family=Id ? FDbcStore::Get().CreatureFamilies().GetById(Id) : nullptr;
        if (Family && !Family->Name.IsEmpty()) lua_pushstring(L2,TCHAR_TO_UTF8(*Family->Name));
        else lua_pushnil(L2);
        return 1;
    });
    lua_register(L, "UnitClassification", [](lua_State* L2) -> int {
        const auto* Handler=ActionHandler(L2);
        lua_pushstring(L2,Handler ? Handler->GetCreatureClassification(ResolveUnit(L2,1)) : "normal");
        return 1;
    });
    lua_register(L, "UnitIsPVP", [](lua_State* L2) -> int {
        const auto* Entity = ResolveUnit(L2, 1);
        const bool Active = Entity && ((Entity->IsUnit() && (Entity->GetFieldByte(UnitField::BYTES_2,1) & 1))
            || (Entity->IsCorpse() && (Entity->GetField(CorpseField::FLAGS) & 4)));
        if (Active) lua_pushinteger(L2, 1);
        else lua_pushnil(L2);
        return 1;
    });
    lua_register(L, "UnitIsPVPFreeForAll", [](lua_State* L2) -> int {
        const auto* Unit = ResolveUnit(L2, 1);
        if (Unit && Unit->IsUnit() && (Unit->GetFieldByte(UnitField::BYTES_2,1) & 4)) lua_pushinteger(L2, 1);
        else lua_pushnil(L2);
        return 1;
    });
    lua_register(L, "UnitIsControlling", [](lua_State* S) -> int {
        const FWowEntity* Unit = ResolveUnit(S, 1);
        if (Unit && Unit->IsUnit() && (Unit->GetField64(UnitField::CHARM) || Unit->GetField64(UnitField::SUMMON)))
            lua_pushinteger(S, 1);
        else
            lua_pushnil(S);
        return 1;
    });
    lua_register(L, "UnitCanAssist", [](lua_State* L2) -> int {
        // UnitCanAssist(unit1, unit2) → boolean (can unit1 assist unit2?)
        FWowLuaContext* Ctx = WowLuaApi::GetContext(L2);
        FWowEntity* Entity1 = ResolveUnit(L2, 1);
        FWowEntity* Entity2 = ResolveUnit(L2, 2);
        const bool bCanAssist = Entity1 && Entity2 &&
            GetUnitRelationship(Ctx, Entity1, Entity2) == EWowUnitRelationship::Friendly;
        lua_pushboolean(L2, bCanAssist ? 1 : 0);
        return 1;
    });
    lua_register(L, "UnitCanCooperate", [](lua_State* L2) -> int {
        // UnitCanCooperate(unit1, unit2) → boolean (can unit1 cooperate with unit2?)
        FWowLuaContext* Ctx = WowLuaApi::GetContext(L2);
        FWowEntity* Entity1 = ResolveUnit(L2, 1);
        FWowEntity* Entity2 = ResolveUnit(L2, 2);
        const bool bCanCooperate = Entity1 && Entity2 &&
            GetUnitRelationship(Ctx, Entity1, Entity2) == EWowUnitRelationship::Friendly;
        lua_pushboolean(L2, bCanCooperate ? 1 : 0);
        return 1;
    });
    lua_register(L, "UnitCanAttack", [](lua_State* L2) -> int {
        // UnitCanAttack(unit1, unit2) → boolean (can unit1 attack unit2?)
        FWowLuaContext* Ctx = WowLuaApi::GetContext(L2);
        FWowEntity* Entity1 = ResolveUnit(L2, 1);
        FWowEntity* Entity2 = ResolveUnit(L2, 2);
        const bool bCanAttack = WowLuaApi::CanUnitAttack(Ctx,Entity1,Entity2);
        lua_pushboolean(L2, bCanAttack ? 1 : 0);
        return 1;
    });
    lua_register(L,"UnitPlayerOrPetInParty",[](lua_State* S)->int {return L_UnitPlayerOrPetInGroup(S,false);});
    lua_register(L,"UnitPlayerOrPetInRaid",[](lua_State* S)->int {return L_UnitPlayerOrPetInGroup(S,true);});
    lua_register(L, "UnitInRaid", [](lua_State* L2) -> int {
        FWowLuaContext* Ctx = WowLuaApi::GetContext(L2);
        if (!Ctx || !Ctx->ConnectionManager)
        {
            lua_pushnil(L2);
            return 1;
        }

        const uint64 UnitGuid = ResolveUnitGuid(L2, 1);
        if (UnitGuid == 0)
        {
            lua_pushnil(L2);
            return 1;
        }

        const FWowGroupInfo& GroupInfo = Ctx->ConnectionManager->PacketHandler.GroupInfo;
        if (GroupInfo.IsEmpty() || !GroupInfo.IsRaidGroup())
        {
            lua_pushnil(L2);
            return 1;
        }

        if (UnitGuid == Ctx->EntityManager->LocalPlayerGuid)
        {
            lua_pushnumber(L2, 1);
            return 1;
        }

        for (int32 MemberIndex = 0; MemberIndex < GroupInfo.Members.Num(); ++MemberIndex)
        {
            if (GroupInfo.Members[MemberIndex].Guid == UnitGuid)
            {
                lua_pushnumber(L2, MemberIndex + 2);
                return 1;
            }
        }

        lua_pushnil(L2);
        return 1;
    });
    lua_register(L, "UnitInParty", [](lua_State* L2) -> int {
        FWowLuaContext* Ctx = WowLuaApi::GetContext(L2);
        if (!Ctx || !Ctx->ConnectionManager)
        {
            lua_pushnil(L2);
            return 1;
        }

        const uint64 UnitGuid = ResolveUnitGuid(L2, 1);
        if (UnitGuid == 0)
        {
            lua_pushnil(L2);
            return 1;
        }

        const FWowGroupInfo& GroupInfo = Ctx->ConnectionManager->PacketHandler.GroupInfo;
        if (GroupInfo.IsEmpty() || GroupInfo.IsRaidGroup())
        {
            lua_pushnil(L2);
            return 1;
        }

        if (UnitGuid == Ctx->EntityManager->LocalPlayerGuid)
        {
            lua_pushnumber(L2, 0);
            return 1;
        }

        for (int32 MemberIndex = 0; MemberIndex < GroupInfo.Members.Num(); ++MemberIndex)
        {
            if (GroupInfo.Members[MemberIndex].Guid == UnitGuid)
            {
                lua_pushnumber(L2, MemberIndex + 1);
                return 1;
            }
        }

        lua_pushnil(L2);
        return 1;
    });
    lua_register(L, "UnitInVehicle", [](lua_State* L2) -> int { lua_pushboolean(L2, 0); return 1; });
    lua_register(L, "UnitOnTaxi", [](lua_State* L2) -> int {
        // UnitOnTaxi(unit) → boolean (true if on taxi/flight)
        FWowEntity* Entity = ResolveUnit(L2, 1);
        if (Entity && Entity->IsUnit()) {
            const auto* Unit = static_cast<FWowUnitEntity*>(Entity);
            lua_pushboolean(L2, Unit->IsOnTaxi());
        } else {
            lua_pushboolean(L2, false);
        }
        return 1;
    });
    const auto UnitIsAFK = L_UnitPresenceFlag<WowPlayerFlags::AFK, WowGroupMemberStatus::AFK>;
    const auto UnitIsDND = L_UnitPresenceFlag<WowPlayerFlags::DND, WowGroupMemberStatus::DND>;
    lua_register(L, "UnitIsAFK", UnitIsAFK);
    lua_register(L, "UnitIsDND", UnitIsDND);
    lua_register(L, "UnitXP", L_UnitXP);
    lua_register(L, "UnitXPMax", L_UnitXPMax);

    // Security/Addon
    lua_register(L, "issecure", [](lua_State* L2) -> int { lua_pushboolean(L2, 1); return 1; });
    lua_register(L, "issecurevariable", [](lua_State* L2) -> int {
        lua_pushboolean(L2, 1);
        lua_pushstring(L2, "");
        return 2;
    });
    lua_register(L, "BNFeaturesEnabled", [](lua_State* L2) -> int { lua_pushboolean(L2, 0); return 1; });
    // The stock ignore panel asks for both Battle.net block counts even while disconnected.
    lua_register(L, "BNGetNumBlocked", [](lua_State* L2) -> int { lua_pushinteger(L2, 0); return 1; });
    lua_register(L, "BNGetNumBlockedToons", [](lua_State* L2) -> int { lua_pushinteger(L2, 0); return 1; });
    lua_register(L, "BNConnected", [](lua_State* L2) -> int { lua_pushboolean(L2, 0); return 1; });
    lua_register(L, "BNFeaturesEnabledAndConnected", [](lua_State* L2) -> int { lua_pushboolean(L2, 0); return 1; });

    // Inventory/Equipment
    lua_register(L, "GetInventoryItemDurability", [](lua_State* L2) -> int {
        lua_pushnumber(L2, 100);
        lua_pushnumber(L2, 100);
        return 2;
    });
    lua_register(L, "InRepairMode", [](lua_State* L2) -> int { lua_pushboolean(L2, 0); return 1; });
    lua_register(L, "GetContainerItemCooldown", [](lua_State* L2) -> int {
        lua_pushnumber(L2, 0);
        lua_pushnumber(L2, 0);
        lua_pushnumber(L2, 0);
        return 3;
    });
    lua_register(L, "CursorHasItem", [](lua_State* L2) -> int {
        FWowLuaContext* C = WowLuaApi::GetContext(L2);
        uint32 Count = 0;
        lua_pushboolean(L2, WowLuaApi::GetGuildBankItemCursor(C, Count) || (C && C->ConnectionManager &&
            (C->ConnectionManager->HasCursorItemPayload() || C->ConnectionManager->HasCursorMerchantPayload())));
        return 1;
    });
    lua_register(L, "CursorHasSpell", L_CursorHasSpell);
    lua_register(L, "IsEquippedAction", [](lua_State* L2) -> int { lua_pushboolean(L2, 0); return 1; });

    // Loot
    lua_register(L, "GetLootRollTimeLeft", [](lua_State* L2) -> int { lua_pushnumber(L2, 0); return 1; });
    lua_register(L, "GetLootRollItemInfo", [](lua_State* L2) -> int {
        lua_pushstring(L2, "");
        lua_pushstring(L2, "");
        lua_pushnumber(L2, 0);
        lua_pushnumber(L2, 1);
        lua_pushboolean(L2, 0);
        lua_pushboolean(L2, 0);
        return 6;
    });
    lua_register(L, "GetLootRollItemLink", [](lua_State* L2) -> int { lua_pushstring(L2, ""); return 1; });

    // Misc
    lua_register(L, "GetNumVoiceSessions", [](lua_State* L2) -> int { lua_pushnumber(L2, 0); return 1; });
    lua_register(L, "GetTrackingTexture", [](lua_State* L2) -> int { lua_pushnil(L2); return 1; });
    lua_register(L, "GetExistingLocales", [](lua_State* L2) -> int { lua_pushstring(L2, "enUS"); return 1; });
    lua_register(L, "GetCursorPosition", L_GetCursorPosition);
    lua_register(L, "GetNumWorldStateUI", [](lua_State* L2) -> int { lua_pushnumber(L2, 0); return 1; });
    lua_register(L, "GetWatchedFactionInfo", [](lua_State* L2) -> int {
        lua_pushstring(L2, "");
        lua_pushnumber(L2, 0);
        lua_pushnumber(L2, 0);
        lua_pushnumber(L2, 0);
        lua_pushnumber(L2, 0);
        return 5;
    });
    lua_register(L, "GetNumFactions", [](lua_State* L2) -> int { lua_pushnumber(L2, 0); return 1; });
    lua_register(L, "GetText", L_GetLocalizedText);
    lua_register(L, "HasPetUI", [](lua_State* S) -> int
    {
        const auto* Context = WowLuaApi::GetContext(S);
        auto* Entities = Context ? Context->EntityManager : nullptr;
        const auto* Player = Entities ? Entities->GetLocalPlayer() : nullptr;
        const auto* Pet = Player ? Entities->FindUnit(Player->GetField64(UnitField::SUMMON)) : nullptr;
        // The action bar can belong to a temporary guardian. The pet sheet
        // requires a loaded creature with the server's pet stats marker.
        const bool bHasPetSheet = Pet && !Pet->IsPlayer() && Pet->GetField(UnitField::PETNUMBER) != 0;
        const auto* Creator = bHasPetSheet ? Entities->FindPlayer(Pet->GetField64(UnitField::CREATEDBY)) : nullptr;
        lua_pushboolean(S, bHasPetSheet);
        lua_pushboolean(S, Creator && Creator->GetClassId() == 3);
        return 2;
    });
    lua_register(L, "PetHasActionBar", L_PetHasActionBar);
    lua_register(L, "HasFullControl", [](lua_State* L2) -> int { lua_pushboolean(L2, 1); return 1; });
    lua_register(L, "GetComboPoints", [](lua_State* L2) -> int {
        luaL_checkstring(L2, 1);
        const FWowLuaContext* Context = WowLuaApi::GetContext(L2);
        const FWowPlayerEntity* Player = Context && Context->EntityManager ? Context->EntityManager->GetLocalPlayer() : nullptr;
        uint8 Points = 0;
        if (Player && Context->ConnectionManager)
        {
            const uint64 Unit = ResolveUnitGuid(L2);
            uint64 TargetGuid = lua_isnoneornil(L2, 2) ? 0 : ResolveUnitGuid(L2, 2);
            if (TargetGuid == 0)
            {
                TargetGuid = static_cast<uint64>(Context->ConnectionManager->GetTargetGuid());
            }
            const auto& Handler = Context->ConnectionManager->PacketHandler;
            if (Unit == Player->Guid && (Player->GetClassId() == 4 || Player->GetClassId() == 11))
                Points = Handler.GetComboPoints(TargetGuid);
            else if (Unit && Unit == Handler.PetActionBar.PetGuid && TargetGuid == Handler.PetActionBar.ComboTarget)
                Points = Handler.PetActionBar.ComboPoints;
        }
        lua_pushinteger(L2, Points);
        return 1;
    });
    lua_register(L, "GetPVPLifetimeStats", [](lua_State* L2) -> int {
        lua_pushnumber(L2, 0);
        lua_pushnumber(L2, 0);
        lua_pushnumber(L2, 0);
        return 3;
    });
    lua_register(L, "GetPVPSessionStats", [](lua_State* L2) -> int {
        lua_pushnumber(L2, 0);
        lua_pushnumber(L2, 0);
        return 2;
    });
    lua_register(L, "GetPVPYesterdayStats", [](lua_State* L2) -> int {
        lua_pushnumber(L2, 0);
        lua_pushnumber(L2, 0);
        lua_pushnumber(L2, 0);
        return 3;
    });
    lua_register(L, "GetPVPThisWeekStats", [](lua_State* L2) -> int {
        lua_pushnumber(L2, 0);
        lua_pushnumber(L2, 0);
        lua_pushnumber(L2, 0);
        return 3;
    });
    lua_register(L, "GetLifetimeHonorableKills", [](lua_State* L2) -> int {
        FWowLuaContext* Ctx = WowLuaApi::GetContext(L2);
        if (Ctx && Ctx->EntityManager)
        {
            FWowPlayerEntity* Player = Ctx->EntityManager->GetLocalPlayer();
            if (Player)
            {
                // Try to read from player honor fields if available
                // Honor kills field isn't defined in current PlayerField enum, return 0 for now
                uint32 HonorKills = 0; // Player->GetField(PlayerField::LIFETIME_HONORABLE_KILLS);
                lua_pushnumber(L2, HonorKills);
                return 1;
            }
        }
        lua_pushnumber(L2, 0);
        return 1;
    });
    lua_register(L, "GetArenaTeam", [](lua_State* L2) -> int { lua_pushnil(L2); return 1; });
    lua_register(L, "GetNumArenaTeams", [](lua_State* L2) -> int { lua_pushnumber(L2, 0); return 1; });
    lua_register(L, "GetNumArenaOpponents", [](lua_State* L2) -> int { lua_pushnumber(L2, 0); return 1; });
    lua_register(L, "IsInArenaTeam", [](lua_State* L2) -> int { lua_pushboolean(L2, 0); return 1; });
    lua_register(L, "GetDodgeChance", L_GetDodgeChance);
    lua_register(L, "GetParryChance", L_GetParryChance);
    lua_register(L, "GetBlockChance", L_GetBlockChance);
    lua_register(L, "GetShieldBlock", [](lua_State* L2) -> int {
        FWowLuaContext* Ctx = WowLuaApi::GetContext(L2);
        if (!Ctx || !Ctx->EntityManager)
        {
            lua_pushnumber(L2, 0);
            return 1;
        }

        // Get player entity
        FWowEntity* Player = Ctx->EntityManager->Find(Ctx->EntityManager->LocalPlayerGuid);
        if (!Player || !Player->IsPlayer())
        {
            lua_pushnumber(L2, 0);
            return 1;
        }

        FWowPlayerEntity* PlayerEntity = static_cast<FWowPlayerEntity*>(Player);

        // Calculate shield block from block rating
        int32 BlockRating = PlayerEntity->GetCombatRating(WowCombatRating::BLOCK);

        // Simple block value calculation - this would need proper rating conversion in real game
        int32 BlockValue = BlockRating; // Simplified, real calculation involves rating-to-percentage conversion

        lua_pushnumber(L2, BlockValue);
        return 1;
    });
    lua_register(L, "GetCritChance", L_GetCritChance);
    lua_register(L, "GetRangedCritChance", L_GetRangedCritChance);
    lua_register(L, "GetSpellCritChance", L_GetSpellCritChance);
    lua_register(L, "GetManaRegen", L_GetManaRegen);
    lua_register(L, "GetExpertise", L_GetExpertise);
    lua_register(L, "GetSpellBonusDamage", L_GetSpellBonusDamage);
    lua_register(L, "GetSpellBonusHealing", L_GetSpellBonusHealing);
    lua_register(L, "GetSpellPenetration", [](lua_State* L2) -> int {
        FWowLuaContext* Ctx = WowLuaApi::GetContext(L2);
        if (Ctx && Ctx->EntityManager)
        {
            FWowPlayerEntity* Player = Ctx->EntityManager->GetLocalPlayer();
            if (Player)
            {
                // Spell penetration isn't a combat rating in WotLK, but could be in stats
                // For now return 0 as it's not commonly tracked
                lua_pushnumber(L2, 0);
                return 1;
            }
        }
        lua_pushnumber(L2, 0);
        return 1;
    });
    lua_register(L, "GetMastery", [](lua_State* L2) -> int {
        // Mastery doesn't exist in WotLK (3.3.5), added in Cataclysm
        lua_pushnumber(L2, 0);
        return 1;
    });
    lua_register(L, "GetHaste", L_GetHaste);
    lua_register(L, "GetVersatility", [](lua_State* L2) -> int {
        // Versatility doesn't exist in WotLK (3.3.5), added in Warlords of Draenor
        lua_pushnumber(L2, 0);
        return 1;
    });

    // ── Final batch: remaining missing functions from error log ──
    lua_register(L, "ResetChatWindows", ResetChatWindows);
    lua_register(L, "GetChatWindowMessages", [](lua_State* State) -> int {
        const int32 Window = luaL_checkinteger(State, 1);
        if (Window < 1 || Window > 10) return 0;
        const auto& Groups = ChatOptions(State).Groups;
        luaL_checkstack(State, Groups.Num(), "chat message groups");
        for (const auto& Group : Groups) lua_pushstring(State, TCHAR_TO_UTF8(*Group));
        return Groups.Num();
    });
    lua_register(L, "AddChatWindowMessages", [](lua_State* State) -> int { return SetChatWindowGroup(State, true); });
    lua_register(L, "RemoveChatWindowMessages", [](lua_State* State) -> int { return SetChatWindowGroup(State, false); });
    lua_register(L, "GetChatWindowChannels", [](lua_State*) -> int { return 0; });
    lua_register(L, "FauxScrollFrame_GetOffset", [](lua_State* L2) -> int { lua_pushnumber(L2, 0); return 1; });
    lua_register(L, "FauxScrollFrame_OnVerticalScroll", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "FauxScrollFrame_Update", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "GetChatWindowInfo", [](lua_State* L2) -> int {
        const auto& Options=ChatOptions(L2);
        lua_pushstring(L2,TCHAR_TO_UTF8(*Options.Name)); lua_pushnumber(L2,Options.FontSize);
        lua_pushnumber(L2,Options.Color.R); lua_pushnumber(L2,Options.Color.G); lua_pushnumber(L2,Options.Color.B); lua_pushnumber(L2,Options.Alpha);
        lua_pushboolean(L2,Options.Shown); lua_pushboolean(L2,Options.Locked);
        if (Options.Dock>0) lua_pushnumber(L2,Options.Dock); else lua_pushnil(L2);
        lua_pushboolean(L2,Options.Uninteractable);
        return 10;
    });
    lua_register(L, "SetChatWindowName", [](lua_State* State) -> int { ChatOptions(State).Name=UTF8_TO_TCHAR(luaL_checkstring(State,2)); return 0; });
    lua_register(L, "SetChatWindowLocked", [](lua_State* State) -> int { ChatOptions(State).Locked=ChatOptionBool(State,2); return 0; });
    lua_register(L, "SetChatWindowUninteractable", [](lua_State* State) -> int { ChatOptions(State).Uninteractable=ChatOptionBool(State,2); return 0; });
    lua_register(L, "SetChatWindowDocked", [](lua_State* State) -> int { ChatOptions(State).Dock=luaL_optinteger(State,2,0); return 0; });
    lua_register(L, "SetChatWindowSize", [](lua_State* State) -> int { ChatOptions(State).FontSize=luaL_checknumber(State,2); return 0; });
    lua_register(L, "SetChatWindowAlpha", [](lua_State* State) -> int { ChatOptions(State).Alpha=FMath::Clamp(float(luaL_checknumber(State,2)),0.f,1.f); return 0; });
    lua_register(L, "SetChatWindowColor", [](lua_State* State) -> int {
        ChatOptions(State).Color=FLinearColor(luaL_checknumber(State,2),luaL_checknumber(State,3),luaL_checknumber(State,4)); return 0;
    });
    lua_register(L, "GetCVarMin", [](lua_State* L2) -> int { lua_pushstring(L2, "0"); return 1; });
    lua_register(L, "GetCVarMax", [](lua_State* L2) -> int { lua_pushstring(L2, "1"); return 1; });
    lua_register(L, "GetNetStats", [](lua_State* L2) -> int {
        lua_pushnumber(L2, 0); lua_pushnumber(L2, 0); lua_pushnumber(L2, 50); lua_pushnumber(L2, 0);
        return 4;
    });
    lua_register(L, "GetSendMailPrice", [](lua_State* L2) -> int { lua_pushnumber(L2, 30); return 1; });
    lua_register(L, "GetVoiceSessionInfo", [](lua_State* L2) -> int {
        lua_pushstring(L2, ""); lua_pushboolean(L2, 0);
        return 2;
    });
    lua_register(L, "IsVoiceChatEnabled", [](lua_State* L2) -> int { lua_pushboolean(L2, 0); return 1; });
    lua_register(L, "PanelTemplates_SetTab", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "RequestBattlefieldPositions", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "GetNumBattlefieldScores", [](lua_State* L2) -> int { lua_pushnumber(L2, 0); return 1; });
    lua_register(L, "RequestBattlefieldScoreData", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "UnitCastingInfo", [](lua_State* L2) -> int {
        // UnitCastingInfo(unit) → spell, rank, displayName, icon, startTime, endTime, isTradeSkill, castID, notInterruptible
        FWowEntity* Entity = ResolveUnit(L2, 1);
        if (Entity && Entity->IsUnit()) {
            FWowUnitEntity* Unit = static_cast<FWowUnitEntity*>(Entity);
            // TODO: Check if unit is casting from spell state
            // For now, return nil (not casting)
        }
        return 0;
    });
    lua_register(L, "MoneyFrame_SetType", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "IsEquippedAction", [](lua_State* L2) -> int {
        // IsEquippedAction(slot) → boolean (true if action corresponds to an equipped item)
        int32 Slot = static_cast<int32>(luaL_checknumber(L2, 1)) - 1; // Convert to 0-based
        FWowLuaContext* Ctx = WowLuaApi::GetContext(L2);
        if (Ctx && Ctx->ConnectionManager && Slot >= 0 && Slot < 144) {
            const TArray<uint32>& ActionButtons = Ctx->ConnectionManager->PacketHandler.ActionButtons;
            if (Slot < ActionButtons.Num()) {
                uint32 Data = ActionButtons[Slot];
                uint8 Type = (Data >> 24) & 0xFF;
                uint32 ItemId = Data & 0x00FFFFFF;
                // TODO: Check if this item ID corresponds to an equipped item
                lua_pushboolean(L2, false);
            } else {
                lua_pushboolean(L2, false);
            }
        } else {
            lua_pushboolean(L2, false);
        }
        return 1;
    });
    lua_register(L, "ScrollFrame_OnScrollRangeChanged", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "IsConsumableAction", [](lua_State* L2) -> int {
        // IsConsumableAction(slot) → boolean (true if action is a consumable)
        int32 Slot = static_cast<int32>(luaL_checknumber(L2, 1)) - 1; // Convert to 0-based
        FWowLuaContext* Ctx = WowLuaApi::GetContext(L2);
        if (Ctx && Ctx->ConnectionManager && Slot >= 0 && Slot < 144) {
            const uint32 Data = Ctx->ConnectionManager->GetActionSlotData(Slot);
            // Type 1 = Item, would need to check item data for consumable flag
            lua_pushboolean(L2, (Data >> 24) == 1);
        } else {
            lua_pushboolean(L2, false);
        }
        return 1;
    });
    lua_register(L, "IsStackableAction", [](lua_State* L2) -> int {
        // IsStackableAction(slot) → boolean (true if action is stackable)
        int32 Slot = static_cast<int32>(luaL_checknumber(L2, 1)) - 1; // Convert to 0-based
        FWowLuaContext* Ctx = WowLuaApi::GetContext(L2);
        if (Ctx && Ctx->ConnectionManager && Slot >= 0 && Slot < 144) {
            const uint32 Data = Ctx->ConnectionManager->GetActionSlotData(Slot);
            // Items can be stackable, would need to check item data
            lua_pushboolean(L2, (Data >> 24) == 1);
        } else {
            lua_pushboolean(L2, false);
        }
        return 1;
    });
    lua_register(L, "IsItemAction", [](lua_State* L2) -> int {
        // IsItemAction(slot) → boolean (true if action is an item)
        int32 Slot = static_cast<int32>(luaL_checknumber(L2, 1)) - 1; // Convert to 0-based
        FWowLuaContext* Ctx = WowLuaApi::GetContext(L2);
        if (Ctx && Ctx->ConnectionManager && Slot >= 0 && Slot < 144) {
            const uint32 Data = Ctx->ConnectionManager->GetActionSlotData(Slot);
            lua_pushboolean(L2, (Data >> 24) == 1); // Type 1 = Item
        } else {
            lua_pushboolean(L2, false);
        }
        return 1;
    });
    lua_register(L, "GetActionBarToggles", [](lua_State* L2) -> int {
        lua_pushnumber(L2, 1); lua_pushnumber(L2, 1); lua_pushnumber(L2, 1); lua_pushnumber(L2, 1);
        return 4;
    });

    lua_register(L, "MoneyFrame_Update", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "IsAutoRepeatAction", L_IsAutoRepeatAction);
    lua_register(L, "OffhandHasWeapon", [](lua_State* L2) -> int {
        FWowLuaContext* Ctx = WowLuaApi::GetContext(L2);
        if (Ctx && Ctx->EntityManager)
        {
            FWowPlayerEntity* Player = Ctx->EntityManager->GetLocalPlayer();
            if (Player)
            {
                // Check offhand equipment slot (slot 16 in WoW)
                uint64 OffhandGuid = Player->GetEquipmentItemGuid(PlayerField::EQUIPMENT_SLOT_OFFHAND);
                if (OffhandGuid != 0)
                {
                    // Find the item entity and check if it's a weapon
                    FWowEntity* ItemEntity = Ctx->EntityManager->Find(OffhandGuid);
                    if (ItemEntity && ItemEntity->IsItem())
                    {
                        // Would need item template to determine weapon type
                        // For now, assume any offhand item could be a weapon
                        lua_pushboolean(L2, 1);
                        return 1;
                    }
                }
            }
        }
        lua_pushboolean(L2, 0);
        return 1;
    });
    lua_register(L, "GetActionText", [](lua_State* L2) -> int {
        FWowLuaContext* Ctx = WowLuaApi::GetContext(L2);
        int32 Slot = static_cast<int32>(luaL_checknumber(L2, 1)) - 1; // Convert to 0-based

        if (Ctx && Ctx->ConnectionManager && Slot >= 0 && Slot < 144)
        {
            if (const uint32 ActionData = Ctx->ConnectionManager->GetActionSlotData(Slot))
            {
                uint8 ActionType = (ActionData >> 24) & 0xFF;
                uint32 ActionId = ActionData & 0x00FFFFFF;

                if (ActionType == FWowEquipmentSet::ActionType)
                {
                    const auto* Set = Ctx->ConnectionManager->PacketHandler.FindEquipmentSet(ActionId);
                    lua_pushstring(L2, Set ? TCHAR_TO_UTF8(*Set->Name) : "");
                    return 1;
                }
                if (ActionType == 0) // Spell action
                {
                    // For spells, return empty string (spells don't have text)
                    lua_pushstring(L2, "");
                    return 1;
                }
                else if (ActionType == 64) // Macro action
                {
                    // For macros, we would need to look up macro name
                    // For now return empty as we don't have macro data structure
                    lua_pushstring(L2, "");
                    return 1;
                }
            }
        }
        lua_pushstring(L2, "");
        return 1;
    });
    lua_register(L, "GetNumVoiceSessionMembersBySessionID", [](lua_State* L2) -> int { lua_pushnumber(L2, 0); return 1; });

    // Priority 4 - Additional missing API functions that cause Lua errors
    lua_register(L, "CanInspect", [](lua_State* L2) -> int { lua_pushboolean(L2, false); return 1; });
    lua_register(L, "InspectUnit", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "GetGuildBankMoney", [](lua_State* L2) -> int { lua_pushnumber(L2, 0); return 1; });
    lua_register(L, "IsSpellKnown", [](lua_State* L2) -> int {
        FWowLuaContext* Ctx = WowLuaApi::GetContext(L2);
        int32 SpellId = static_cast<int32>(luaL_checknumber(L2, 1));

        if (Ctx && Ctx->ConnectionManager && SpellId > 0)
        {
            const TSet<uint32>& KnownSpells = Ctx->ConnectionManager->PacketHandler.KnownSpells;
            bool bKnown = KnownSpells.Contains(static_cast<uint32>(SpellId));
            lua_pushboolean(L2, bKnown ? 1 : 0);
            return 1;
        }

        lua_pushboolean(L2, 0);
        return 1;
    });
    lua_register(L, "GetSpellCharges", [](lua_State* L2) -> int {
        // Spell charges system doesn't exist in WotLK (3.3.5)
        lua_pushnil(L2);
        return 1;
    });
    lua_register(L, "GetInventoryItemCount", [](lua_State* L2) -> int {
        FWowEntity* Entity = ResolveUnit(L2, 1);
        int32 SlotIndex = static_cast<int32>(luaL_optinteger(L2, 2, 0));

        if (!Entity || !Entity->IsPlayer())
        {
            lua_pushnumber(L2, 0);
            return 1;
        }

        FWowPlayerEntity* Player = static_cast<FWowPlayerEntity*>(Entity);

        // Get equipment item GUID for this slot (equipment slots 0-18)
        if (SlotIndex >= 0 && SlotIndex < 19)
        {
            uint64 ItemGuid = Player->GetEquipmentItemGuid(SlotIndex);
            if (ItemGuid != 0)
            {
                lua_pushnumber(L2, 1); // Equipped items count as 1
                return 1;
            }
        }

        lua_pushnumber(L2, 0);
        return 1;
    });
    lua_register(L, "GetInventoryItemQuality", [](lua_State* L2) -> int {
        FWowLuaContext* Ctx = WowLuaApi::GetContext(L2);
        FWowEntity* Entity = ResolveUnit(L2, 1);
        int32 SlotIndex = static_cast<int32>(luaL_optinteger(L2, 2, 0));

        if (!Ctx || !Ctx->EntityManager || !Entity || !Entity->IsPlayer())
        {
            lua_pushnil(L2);
            return 1;
        }

        FWowPlayerEntity* Player = static_cast<FWowPlayerEntity*>(Entity);

        // Get equipment item GUID for this slot
        if (SlotIndex >= 0 && SlotIndex < 19)
        {
            uint64 ItemGuid = Player->GetEquipmentItemGuid(SlotIndex);
            if (ItemGuid != 0)
            {
                // Try to find the item entity to get its quality
                FWowEntity* ItemEntity = Ctx->EntityManager->Find(ItemGuid);
                if (ItemEntity && ItemEntity->IsItem())
                {
                    // Quality is typically stored in item fields or we default to common
                    lua_pushnumber(L2, 1); // 1 = common (white)
                    return 1;
                }
                else
                {
                    // No item entity found but slot has item, default quality
                    lua_pushnumber(L2, 1); // 1 = common (white)
                    return 1;
                }
            }
        }

        lua_pushnil(L2);
        return 1;
    });
    lua_register(L, "IsEquippedItemType", [](lua_State* L2) -> int { lua_pushboolean(L2, false); return 1; });
    lua_register(L, "GetShapeshiftFormCooldown", [](lua_State* L2) -> int {
        lua_pushnumber(L2, 0); lua_pushnumber(L2, 0); lua_pushnumber(L2, 1);
        return 3;
    });
    lua_register(L, "GetPetActionInfo", L_GetPetActionInfo);
    lua_register(L, "GetPetActionsUsable", L_GetPetActionsUsable);
    lua_register(L, "UnitInRange", [](lua_State* L2) -> int {
        // UnitInRange(unit) → boolean (true if unit is in range)
        FWowEntity* Entity = ResolveUnit(L2, 1);
        if (Entity) {
            // TODO: Calculate actual distance based on spell ranges, interaction distance, etc.
            // For now, return true (assume in range)
            lua_pushboolean(L2, true);
        } else {
            lua_pushboolean(L2, false);
        }
        return 1;
    });
    lua_register(L, "SpellIsTargeting", [](lua_State* L2) -> int {
        // SpellIsTargeting() → boolean (true if in targeting mode)
        lua_pushboolean(L2, false);
        return 1;
    });
    lua_register(L, "SpellStopCasting", [](lua_State* L2) -> int {
        FWowLuaContext* Ctx = WowLuaApi::GetContext(L2);
        if (Ctx && Ctx->ConnectionManager) {
            // TODO: Send CMSG_CANCEL_CAST when opcode is available
            UE_LOG(LogWowLuaStub, Log, TEXT("SpellStopCasting: canceling current cast"));
        }
        return 0;
    });
    lua_register(L, "SpellStopTargeting", [](lua_State* L2) -> int {
        // Cancel targeting mode - no-op for now but accept silently
        UE_LOG(LogWowLuaStub, Verbose, TEXT("SpellStopTargeting: stopping targeting mode"));
        return 0;
    });
    lua_register(L, "GetRuneCooldown", [](lua_State* L2) -> int {
        const int32 Slot = luaL_checkint(L2, 1) - 1;
        if (Slot < 0 || Slot >= 8) return luaL_error(L2, "Invalid slot");
        const auto* C = WowLuaApi::GetContext(L2);
        if (!C || !C->ConnectionManager || !C->ConnectionManager->PacketHandler.EntityManager.GetLocalPlayer()) return 0;
        const auto& Packets = C->ConnectionManager->PacketHandler;
        const double Start = Slot < Packets.RuneCount ? Packets.Runes[Slot].Started : 0;
        lua_pushnumber(L2, Start); lua_pushnumber(L2, Packets.GetRuneDuration(Slot)); lua_pushboolean(L2, Start == 0);
        return 3;
    });
    lua_register(L, "GetRuneType", [](lua_State* L2) -> int {
        const auto* C = WowLuaApi::GetContext(L2);
        if (!C || !C->ConnectionManager || !C->ConnectionManager->PacketHandler.EntityManager.GetLocalPlayer()) return 0;
        const auto& Packets = C->ConnectionManager->PacketHandler;
        const int32 Slot = luaL_checkint(L2, 1) - 1;
        if (Slot < 0 || Slot >= Packets.RuneCount) return 0;
        lua_pushinteger(L2, Packets.Runes[Slot].Type + 1);
        return 1;
    });
    // GetMinimapZoneText — real implementation registered earlier (L_GetMinimapZoneText)
    lua_register(L, "SetMapToCurrentZone", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "GetPlayerMapPosition2", [](lua_State* L2) -> int {
        lua_pushnumber(L2, 0); lua_pushnumber(L2, 0);
        return 2;
    });
    // UI panel toggle functions — toggle FrameXML frames by name
    auto ToggleFrameByName = [](lua_State* L2, const char* FrameName) {
        FWowLuaContext* C = WowLuaApi::GetContext(L2);
        if (!C || !C->FrameManager) return;
        int64 H = C->FrameManager->FindFrame(FString(FrameName));
        if (H >= 0)
        {
            bool bVis = C->FrameManager->IsFrameVisible(H);
            C->FrameManager->SetFrameVisible(H, !bVis);
            UE_LOG(LogWowLuaStub, Log, TEXT("Toggle %s: %s"), UTF8_TO_TCHAR(FrameName), bVis ? TEXT("Hide") : TEXT("Show"));
        }
    };
    lua_register(L, "ToggleCharacter", [](lua_State* L2) -> int {
        FWowLuaContext* C = WowLuaApi::GetContext(L2);
        if (C && C->FrameManager) {
            int64 H = C->FrameManager->FindFrame(TEXT("CharacterFrame"));
            if (H >= 0) { bool v = C->FrameManager->IsFrameVisible(H); C->FrameManager->SetFrameVisible(H, !v); }
        }
        return 0;
    });
    lua_register(L, "ToggleSpellBook", L_ToggleSpellBook);
    lua_register(L, "ToggleTalentFrame", [](lua_State* L2) -> int {
        FWowLuaContext* C = WowLuaApi::GetContext(L2);
        if (C && C->FrameManager) {
            int64 H = C->FrameManager->FindFrame(TEXT("PlayerTalentFrame"));
            if (H >= 0) { bool v = C->FrameManager->IsFrameVisible(H); C->FrameManager->SetFrameVisible(H, !v); }
        }
        return 0;
    });
    lua_register(L, "ToggleFriendsFrame", [](lua_State* L2) -> int {
        FWowLuaContext* C = WowLuaApi::GetContext(L2);
        if (C && C->FrameManager) {
            int64 H = C->FrameManager->FindFrame(TEXT("FriendsFrame"));
            if (H >= 0) { bool v = C->FrameManager->IsFrameVisible(H); C->FrameManager->SetFrameVisible(H, !v); }
        }
        return 0;
    });
    lua_register(L, "ToggleQuestLog", [](lua_State* L2) -> int {
        FWowLuaContext* C = WowLuaApi::GetContext(L2);
        if (C && C->FrameManager) {
            int64 H = C->FrameManager->FindFrame(TEXT("QuestLogFrame"));
            if (H >= 0) { bool v = C->FrameManager->IsFrameVisible(H); C->FrameManager->SetFrameVisible(H, !v); }
        }
        return 0;
    });
    lua_register(L, "IdleWowMapCommand", [](lua_State* S) -> int { auto* C=WowLuaApi::GetContext(S); if(C && C->FrameManager && C->FrameManager->OnMapCommand) C->FrameManager->OnMapCommand(luaL_optinteger(S,1,0)); return 0; });
    lua_register(L, "ToggleWorldMap", [](lua_State* S) -> int { auto* C=WowLuaApi::GetContext(S); if(C && C->FrameManager && C->FrameManager->OnMapCommand) C->FrameManager->OnMapCommand(0); return 0; });
    lua_register(L, "OpenWorldMap", [](lua_State* S) -> int { auto* C=WowLuaApi::GetContext(S); if(C && C->FrameManager && C->FrameManager->OnMapCommand) { const auto H=C->FrameManager->FindFrame(TEXT("WorldMapFrame")); if(H>=0 && !C->FrameManager->IsFrameHierarchyShown(H)) C->FrameManager->OnMapCommand(0); } return 0; });
    lua_register(L, "CloseWorldMap", [](lua_State* S) -> int { auto* C=WowLuaApi::GetContext(S); if(C && C->FrameManager && C->FrameManager->OnMapCommand) C->FrameManager->OnMapCommand(3); return 0; });
    lua_register(L, "GetCoinText", L_GetCoinText);
    // ShowUIPanel(frame) / HideUIPanel(frame) — THE core panel management functions
    // Every WoW UI panel (spellbook, character, quest log etc.) uses these
    lua_register(L, "ShowUIPanel", [](lua_State* L2) -> int {
        FWowLuaContext* C = WowLuaApi::GetContext(L2);
        if (!C || !C->FrameManager || !lua_istable(L2, 1)) return 0;
        lua_getfield(L2, 1, "__handle");
        if (lua_isnumber(L2, -1)) {
            int64 H = static_cast<int64>(lua_tointeger(L2, -1));
            C->FrameManager->SetFrameVisible(H, true);
        }
        lua_pop(L2, 1);
        // Also call frame:Show() via Lua so scripts fire
        lua_getfield(L2, 1, "Show");
        if (lua_isfunction(L2, -1)) {
            lua_pushvalue(L2, 1);
            lua_pcall(L2, 1, 0, 0);
        } else {
            lua_pop(L2, 1);
        }
        return 0;
    });
    lua_register(L, "HideUIPanel", [](lua_State* L2) -> int {
        FWowLuaContext* C = WowLuaApi::GetContext(L2);
        if (!C || !C->FrameManager || !lua_istable(L2, 1)) return 0;
        lua_getfield(L2, 1, "__handle");
        if (lua_isnumber(L2, -1)) {
            int64 H = static_cast<int64>(lua_tointeger(L2, -1));
            C->FrameManager->SetFrameVisible(H, false);
        }
        lua_pop(L2, 1);
        // Also call frame:Hide() via Lua so scripts fire
        lua_getfield(L2, 1, "Hide");
        if (lua_isfunction(L2, -1)) {
            lua_pushvalue(L2, 1);
            lua_pcall(L2, 1, 0, 0);
        } else {
            lua_pop(L2, 1);
        }
        return 0;
    });
    lua_register(L, "GetUIPanel", [](lua_State* L2) -> int { lua_pushnil(L2); return 1; });
    lua_register(L, "CloseMenus", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "AcceptGroup", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "DeclineGroup", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "UnitIsUnit", [](lua_State* L2) -> int {
        if(lua_isnoneornil(L2,1) || lua_isnoneornil(L2,2)) {lua_pushnil(L2); return 1;}
        const auto* First=ResolveUnit(L2,1); const auto* Second=ResolveUnit(L2,2);
        if(First && Second && First->Guid && First->Guid==Second->Guid) lua_pushinteger(L2,1); else lua_pushnil(L2);
        return 1;
    });
    lua_register(L, "UnitReaction", [](lua_State* L2) -> int {
        FWowLuaContext* Ctx = WowLuaApi::GetContext(L2);
        if (!Ctx || !Ctx->EntityManager)
        {
            lua_pushnumber(L2, 4); // neutral
            return 1;
        }

        FWowEntity* Unit1 = ResolveUnit(L2, 1);
        FWowEntity* Unit2 = ResolveUnit(L2, 2);

        if (!Unit1 || !Unit2)
        {
            lua_pushnumber(L2, 4); // neutral
            return 1;
        }

        lua_pushnumber(L2, WowLuaApi::UnitReactionRank(Ctx, Unit1, Unit2));
        return 1;
    });

    lua_register(L, "PromoteToLeader", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "DemoteAssistant", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "UninviteUnit", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "LeaveParty", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "ConvertToRaid", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "ConvertToParty", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "SetLootMethod", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "GetLootMethod", [](lua_State* L2) -> int { lua_pushstring(L2, "freeforall"); lua_pushnil(L2); lua_pushnil(L2); return 3; });
    lua_register(L, "GetLootThreshold", [](lua_State* L2) -> int { lua_pushnumber(L2, 2); return 1; });
    lua_register(L, "SetLootThreshold", [](lua_State* L2) -> int { return 0; });

    // Missing global functions from remaining errors
    lua_register(L, "GetGlobalString", [](lua_State* L2) -> int {
        const char* key = luaL_optstring(L2, 1, "");
        lua_getglobal(L2, key);
        if (lua_isnil(L2, -1)) { lua_pop(L2, 1); lua_pushstring(L2, key); }
        return 1;
    });
    lua_register(L, "IsReferAFriendLinked", [](lua_State* L2) -> int {
        lua_pushboolean(L2, false);
        return 1;
    });
    lua_register(L, "HasLFGRestrictions", [](lua_State* L2) -> int {
        lua_pushboolean(L2, false);
        return 1;
    });
    lua_register(L, "CanChangePlayerDifficulty", [](lua_State* L2) -> int {
        lua_pushboolean(L2, false);
        return 1;
    });
    lua_register(L, "GetInstanceInfo", L_GetInstanceInfo);
    lua_register(L, "GetSummonFriendCooldown", [](lua_State* L2) -> int {
        lua_pushnumber(L2, 0);
        lua_pushnumber(L2, 0);
        return 2;
    });
    lua_register(L, "CanSummonFriend", [](lua_State* L2) -> int {
        lua_pushboolean(L2, false);
        return 1;
    });
    lua_register(L, "CanGrantLevel", [](lua_State* L2) -> int {
        lua_pushboolean(L2, false);
        return 1;
    });
    lua_register(L, "SummonFriend", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "GrantLevel", [](lua_State* L2) -> int { return 0; });

    // Missing functions from error logs
    lua_register(L, "UnitInBattleground", [](lua_State* L2) -> int {
        const auto* Ctx=WowLuaApi::GetContext(L2);
        const auto* Handler=Ctx && Ctx->ConnectionManager ? &Ctx->ConnectionManager->PacketHandler : nullptr;
        const auto* Map=Handler ? FDbcStore::Get().Maps().GetById(Handler->CurrentMapId) : nullptr;
        const uint64 Guid=lua_isstring(L2,1) && Map && (Map->MapType==3 || Map->MapType==4) ? ResolveUnitGuid(L2) : 0;
        if(Guid && Handler->GroupInfo.IsRaidGroup() && !Handler->GroupInfo.IsEmpty())
        {
            if(Guid==Ctx->EntityManager->LocalPlayerGuid)
            {
                lua_pushinteger(L2,0);
                return 1;
            }
            const int32 Index=Handler->GroupInfo.Members.IndexOfByPredicate([Guid](const FWowGroupMember& Member) {return Member.Guid==Guid;});
            if(Index!=INDEX_NONE)
            {
                lua_pushinteger(L2,Index+1);
                return 1;
            }
        }
        lua_pushnil(L2);
        return 1;
    });
    lua_register(L, "Sound_ChatSystem_GetNumInputDrivers", [](lua_State* L2) -> int { lua_pushnumber(L2, 0); return 1; });
    lua_register(L, "Sound_ChatSystem_GetInputDriverNameByIndex", [](lua_State* L2) -> int { lua_pushstring(L2, "Default"); return 1; });
    lua_register(L, "GetRefreshRates", [](lua_State* L2) -> int {
        lua_pushnumber(L2, 60);
        return 1;
    });
    lua_register(L, "GetMultisampleFormats", [](lua_State* L2) -> int {
        // Blizzard expects colorBits, depthBits, sampleCount triples.
        lua_pushnumber(L2, 24);
        lua_pushnumber(L2, 24);
        lua_pushnumber(L2, 1);
        return 3;
    });
    lua_register(L, "GetLFGProposal", [](lua_State* L2) -> int { lua_pushnil(L2); return 1; });
    lua_register(L, "GetVoiceCurrentSessionID", [](lua_State* L2) -> int { lua_pushnumber(L2, 0); return 1; });
    lua_register(L, "GetVoiceSessionMemberInfoBySessionID", [](lua_State* L2) -> int { lua_pushnil(L2); return 1; });
    lua_register(L, "VoiceChat_Toggle", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "IsVoiceChatAllowedByServer", [](lua_State* L2) -> int { lua_pushboolean(L2, false); return 1; });

    // LFG/LFR functions
    lua_register(L, "GetLFGMode", [](lua_State* L2) -> int { lua_pushnil(L2); return 1; });
    lua_register(L, "GetLFGRoles", [](lua_State* L2) -> int { lua_pushboolean(L2, false); lua_pushboolean(L2, false); lua_pushboolean(L2, false); return 3; });
    lua_register(L, "GetLFGQueueStats", [](lua_State* L2) -> int { lua_pushboolean(L2, false); return 1; });
    lua_register(L, "GetBattlefieldStatus", [](lua_State* L2) -> int { lua_pushstring(L2, "none"); return 1; });

    // Missing video/display
    lua_register(L, "GetMaxMultisampleFormat", [](lua_State* L2) -> int { lua_pushnumber(L2, 1); return 1; });
    lua_register(L, "RestartGx", [](lua_State* L2) -> int { return 0; });

    // BattleNet
    lua_register(L, "BNGetNumFriendInvites", [](lua_State* L2) -> int { lua_pushnumber(L2, 0); return 1; });
    lua_register(L, "BNGetNumFriends", L_BNGetNumFriends);
    lua_register(L, "BNGetFriendInfo", [](lua_State* L2) -> int { lua_pushnil(L2); return 1; });
    lua_register(L, "BNGetInfo", [](lua_State* L2) -> int { lua_pushnil(L2); lua_pushnil(L2); lua_pushnil(L2); lua_pushnil(L2); lua_pushnumber(L2, 0); lua_pushnil(L2); lua_pushnil(L2); lua_pushboolean(L2, false); lua_pushnil(L2); return 9; });
    lua_register(L, "BNSendWhisper", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "BNInviteFriend", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "BNSetCustomMessage", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "BNGetFriendInviteInfo", [](lua_State* L2) -> int { lua_pushnil(L2); return 1; });


    // Missing functions that cause OnLoad errors
    lua_register(L, "GetModifiedClick", L_GetModifiedClick);
    lua_register(L, "IsModifiedClick", L_IsModifiedClick);
    lua_register(L, "SetModifiedClick", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "GetModifiedClickAction", [](lua_State* L2) -> int { lua_pushnil(L2); return 1; });
    lua_register(L, "GetLFGInfoServer", [](lua_State* L2) -> int {
        // Returns: isQueued, bgName, bgID, isRegistered, suspend, queueType
        lua_pushboolean(L2, false);
        lua_pushstring(L2, "");
        lua_pushnumber(L2, 0);
        lua_pushboolean(L2, false);
        lua_pushboolean(L2, false);
        lua_pushstring(L2, "none");
        return 6;
    });
    lua_register(L, "GetVoiceChatMode", [](lua_State* L2) -> int { lua_pushnumber(L2, 0); return 1; });
    lua_register(L, "BNGetNumFriendInvites", [](lua_State* L2) -> int { lua_pushnumber(L2, 0); return 1; });
    lua_register(L, "GetTrackingTexture", [](lua_State* L2) -> int { lua_pushstring(L2, "Interface\\Minimap\\Tracking\\None"); return 1; });
    lua_register(L, "GetInventorySlotInfo", L_GetInventorySlotInfo);

    // Rune frame (Death Knight)
    lua_register(L, "GetRuneCount", [](lua_State* L2) -> int {
        const auto* C = WowLuaApi::GetContext(L2);
        if (!C || !C->ConnectionManager || !C->ConnectionManager->PacketHandler.EntityManager.GetLocalPlayer()) return 0;
        const auto& Packets = C->ConnectionManager->PacketHandler;
        const int32 Slot = luaL_checkint(L2, 1) - 1;
        if (Slot < 0 || Slot >= 8) return 0;
        lua_pushinteger(L2, Slot < Packets.RuneCount && !Packets.Runes[Slot].Started ? 1 : 0);
        return 1;
    });

    // Class color sort order table
    lua_register(L, "GetLFGRoleUpdate", [](lua_State* L2) -> int { lua_pushboolean(L2, false); return 1; });
    lua_register(L, "GetNumClasses", [](lua_State* L2) -> int { lua_pushnumber(L2, 10); return 1; });
    lua_register(L, "GetClassInfo", L_GetClassInfo);

    // Remaining missing functions from OnLoad errors
    lua_register(L, "IsPartyLFG", [](lua_State* L2) -> int {
        FWowLuaContext* Ctx = WowLuaApi::GetContext(L2);
        if (Ctx && Ctx->ConnectionManager)
        {
            lua_pushboolean(L2, Ctx->ConnectionManager->PacketHandler.GroupInfo.IsLfgGroup());
        }
        else
        {
            lua_pushboolean(L2, false);
        }
        return 1;
    });
    lua_register(L, "GetLFGRandomDungeonInfo", [](lua_State* L2) -> int { lua_pushnil(L2); return 1; });
    lua_register(L, "BNGetFriendInfo", [](lua_State* L2) -> int {
        // Returns multiple values: presenceID, presenceName, battleTag, isBattleTagPresence, toonName, toonID, client, isOnline, lastOnline, isAFK, isDND, messageText, noteText, isRIDFriend, broadcastTime, canSoR
        for (int i = 0; i < 16; i++) lua_pushnil(L2);
        return 16;
    });
    lua_register(L, "BNGetNumFOF", [](lua_State* L2) -> int { lua_pushnumber(L2, 0); return 1; });
    lua_register(L, "GetNumDisplayChannels", [](lua_State* L2) -> int { lua_pushnumber(L2, 0); return 1; });
    lua_register(L, "GetChannelDisplayInfo", [](lua_State* L2) -> int { lua_pushnil(L2); return 1; });
    lua_register(L, "IsInLFGDungeon", [](lua_State* L2) -> int { lua_pushboolean(L2, false); return 1; });
    lua_register(L, "GetLFGDungeonInfo", [](lua_State* L2) -> int { lua_pushnil(L2); return 1; });
    lua_register(L, "SetLFGDungeon", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "LFGGetDungeonInfoByID", [](lua_State* L2) -> int { lua_pushnil(L2); return 1; });
    lua_register(L, "SetLFGRoles", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "GetPendingInviteConfirmations", [](lua_State* L2) -> int { lua_pushnil(L2); return 1; });

    // Functions that fix remaining OnLoad errors

    // UI toggle functions (called from keybinds — FrameXML should define these,
    // but we register fallback stubs in case the FrameXML versions failed to load)
    lua_register(L, "ToggleBackpack", [](lua_State* L2) -> int {
        FWowLuaContext* C = WowLuaApi::GetContext(L2);
        if (C && C->FrameManager) {
            // Try ContainerFrame1 (backpack)
            int64 H = C->FrameManager->FindFrame(TEXT("ContainerFrame1"));
            if (H >= 0) {
                bool v = C->FrameManager->IsFrameVisible(H);
                C->FrameManager->SetFrameVisible(H, !v);
                UE_LOG(LogWowLuaStub, Log, TEXT("ToggleBackpack: %s"), v ? TEXT("Hide") : TEXT("Show"));
            }
        }
        return 0;
    });
    lua_register(L, "ToggleSpellBook", L_ToggleSpellBook);
    // NOTE: ToggleCharacter is registered earlier with a full implementation that
    // toggles CharacterFrame visibility. Do NOT re-register here.

    // Chat frame utility functions (normally defined in ChatFrame.lua)
    lua_register(L, "ChatEdit_SetLastActiveWindow", [](lua_State* L2) -> int {
        // ChatEdit_SetLastActiveWindow(editBox) - store active chat edit box reference
        if (!lua_isnil(L2, 1)) {
            lua_pushvalue(L2, 1);
            lua_setglobal(L2, "_LastActiveChatEditBox");
            UE_LOG(LogWowLuaStub, Verbose, TEXT("ChatEdit_SetLastActiveWindow: stored active edit box"));
        }
        return 0;
    });
    lua_register(L, "ChatEdit_GetActiveWindow", [](lua_State* L2) -> int {
        // ChatEdit_GetActiveWindow() → editBox or nil
        lua_getglobal(L2, "_LastActiveChatEditBox");
        if (lua_isnil(L2, -1)) {
            // Return ChatFrame1EditBox as fallback
            lua_getglobal(L2, "ChatFrame1EditBox");
        }
        return 1;
    });
    lua_register(L, "ChatEdit_SetLastTellTarget", [](lua_State* L2) -> int {
        // ChatEdit_SetLastTellTarget(name) - store last whisper target
        const char* Name = luaL_checkstring(L2, 1);
        lua_pushstring(L2, Name);
        lua_setglobal(L2, "_LastTellTarget");
        UE_LOG(LogWowLuaStub, Verbose, TEXT("ChatEdit_SetLastTellTarget: %s"), UTF8_TO_TCHAR(Name));
        return 0;
    });
	    lua_register(L, "FCF_GetCurrentChatFrame", [](lua_State* L2) -> int {
	        lua_getglobal(L2, "ChatFrame1");
	        return 1;
	    });
	    lua_register(L, "SetChatWindowShown", [](lua_State* L2) -> int {
	        ChatOptions(L2).Shown=ChatOptionBool(L2,2);
	        return 0;
	    });
	    lua_register(L, "FCFDock_GetChatFrames", [](lua_State* L2) -> int {
	        lua_newtable(L2);
	        return 1;
	    });
    lua_register(L, "GetVoiceChatMode", [](lua_State* L2) -> int { lua_pushnumber(L2, 0); return 1; });

    // Critical functions needed by FrameXML Lua files during load
    lua_register(L, "FillLocalizedClassList", L_FillLocalizedClassList);

    // Trade system
    lua_register(L, "GetCursorMoney", [](lua_State* L2) -> int { lua_pushnumber(L2, 0); return 1; });
    lua_register(L, "GetPlayerTradeMoney", [](lua_State* L2) -> int { lua_pushnumber(L2, 0); return 1; });
    lua_register(L, "GetTargetTradeMoney", [](lua_State* L2) -> int { lua_pushnumber(L2, 0); return 1; });
    lua_register(L, "GetTradePlayerItemLink", [](lua_State* L2) -> int { lua_pushnil(L2); return 1; });
    lua_register(L, "GetTradeTargetItemLink", [](lua_State* L2) -> int { lua_pushnil(L2); return 1; });
    lua_register(L, "GetTradePlayerItemInfo", [](lua_State* L2) -> int { lua_pushnil(L2); return 1; });
    lua_register(L, "GetTradeTargetItemInfo", [](lua_State* L2) -> int { lua_pushnil(L2); return 1; });
    lua_register(L, "GetNumTradeItems", [](lua_State* L2) -> int { lua_pushnumber(L2, 0); return 1; });

    // Container/item operations
    lua_register(L, "PickupContainerItem", L_PickupContainerItem);
    lua_register(L, "UseContainerItem", L_UseContainerItem);
    lua_register(L, "SplitContainerItem", L_SplitContainerItem);
    lua_register(L, "PickupInventoryItem", L_PickupInventoryItem);
    lua_register(L, "UseInventoryItem", L_UseInventoryItem);
    lua_register(L, "AutoEquipCursorItem", L_AutoEquipCursorItem);
    lua_register(L, "DropItemOnUnit", L_DropItemOnUnit);
    lua_register(L, "PutItemInBackpack", L_PutItemInBackpack);
    lua_register(L, "PutItemInBag", L_PutItemInBag);
    lua_register(L, "DeleteCursorItem", L_DeleteCursorItem);

    // Chat window saved state (persistence)
    lua_register(L, "GetChatWindowSavedDimensions", [](lua_State* L2) -> int {
        const auto& Options=ChatOptions(L2);
        lua_pushnumber(L2,Options.Width); lua_pushnumber(L2,Options.Height);
        return 2;
    });
    lua_register(L, "GetChatWindowSavedPosition", [](lua_State* L2) -> int {
        const auto& Options=ChatOptions(L2);
        // Offsets are normalized fractions, not pixel offsets. Without saved
        // state, retain the XML anchor rather than moving the chat offscreen.
        if (Options.Point.IsEmpty()) return 0;
        lua_pushstring(L2,TCHAR_TO_UTF8(*Options.Point));
        lua_pushnumber(L2,Options.OffsetX); lua_pushnumber(L2,Options.OffsetY); return 3;
    });
    lua_register(L, "SetChatWindowSavedDimensions", [](lua_State* State) -> int {
        auto& Options=ChatOptions(State); Options.Width=luaL_checknumber(State,2); Options.Height=luaL_checknumber(State,3); return 0;
    });
    lua_register(L, "SetChatWindowSavedPosition", [](lua_State* State) -> int {
        auto& Options=ChatOptions(State); Options.Point=UTF8_TO_TCHAR(luaL_checkstring(State,2));
        Options.OffsetX=luaL_checknumber(State,3); Options.OffsetY=luaL_checknumber(State,4); return 0;
    });

    // Party member lookup
    lua_register(L, "GetPartyMember", [](lua_State* L2) -> int {
        int32 Index = static_cast<int32>(luaL_optnumber(L2, 1, 0));
        FWowLuaContext* Ctx = WowLuaApi::GetContext(L2);
        if (Ctx && Ctx->ConnectionManager && Index >= 1 && Index <= 4)
        {
            const FWowGroupInfo& GroupInfo = Ctx->ConnectionManager->PacketHandler.GroupInfo;
            int32 PartyIdx = Index - 1;
            if (PartyIdx < GroupInfo.Members.Num())
            {
                lua_pushnumber(L2, PartyIdx + 1);
                return 1;
            }
        }
        lua_pushnil(L2);
        return 1;
    });

    // Ready check
    lua_register(L, "GetReadyCheckStatus", [](lua_State* L2) -> int {
        FWowLuaContext* Ctx = WowLuaApi::GetContext(L2);
        if (!Ctx || !Ctx->ConnectionManager || !Ctx->EntityManager)
        {
            lua_pushnil(L2);
            return 1;
        }

        const uint64 UnitGuid = ResolveUnitGuid(L2, 1);
        if (UnitGuid == 0)
        {
            lua_pushnil(L2);
            return 1;
        }

        const FWowPacketHandler& PacketHandler = Ctx->ConnectionManager->PacketHandler;
        if (!PacketHandler.ReadyCheck.bActive)
        {
            lua_pushnil(L2);
            return 1;
        }

        const bool bIsLocalPlayer = UnitGuid == Ctx->EntityManager->LocalPlayerGuid;
        const FWowGroupMember* Member = bIsLocalPlayer ? nullptr : PacketHandler.GroupInfo.FindMember(UnitGuid);
        const bool bOnline = bIsLocalPlayer
            || (Member && (Member->Status & WowGroupMemberStatus::ONLINE) != 0);

        const uint8* ResponseState = PacketHandler.ReadyCheck.FindResponse(UnitGuid);
        if (!bOnline && ResponseState == nullptr)
        {
            lua_pushstring(L2, "notready");
            return 1;
        }

        if (ResponseState == nullptr)
        {
            lua_pushstring(L2, "waiting");
            return 1;
        }

        lua_pushstring(L2, (*ResponseState == WowReadyCheckResponse::READY) ? "ready" : "notready");
        return 1;
    });
    lua_register(L, "GetReadyCheckTimeLeft", [](lua_State* L2) -> int {
        FWowLuaContext* Ctx = WowLuaApi::GetContext(L2);
        if (!Ctx || !Ctx->ConnectionManager)
        {
            lua_pushnumber(L2, 0);
            return 1;
        }

        lua_pushnumber(L2, Ctx->ConnectionManager->PacketHandler.ReadyCheck.GetTimeLeftSeconds());
        return 1;
    });
    lua_register(L, "DoReadyCheck", [](lua_State* L2) -> int {
        FWowLuaContext* Ctx = WowLuaApi::GetContext(L2);
        if (Ctx && Ctx->ConnectionManager)
        {
            Ctx->ConnectionManager->SendStartReadyCheck();
        }
        return 0;
    });
    lua_register(L, "ConfirmReadyCheck", [](lua_State* L2) -> int {
        FWowLuaContext* Ctx = WowLuaApi::GetContext(L2);
        if (Ctx && Ctx->ConnectionManager)
        {
            Ctx->ConnectionManager->SendReadyCheckConfirm(lua_toboolean(L2, 1) != 0);
        }
        return 0;
    });

    // Vehicle UI
    lua_register(L, "UnitHasVehicleUI", [](lua_State* L2) -> int { lua_pushboolean(L2, false); return 1; });
    lua_register(L, "UnitControllingVehicle", [](lua_State* L2) -> int { lua_pushboolean(L2, false); return 1; });
    lua_register(L, "UnitUsingVehicle", [](lua_State* L2) -> int { lua_pushboolean(L2, false); return 1; });
    lua_register(L, "CanExitVehicle", [](lua_State* L2) -> int { lua_pushboolean(L2, false); return 1; });
    lua_register(L, "GetVehicleUIIndicator", [](lua_State* L2) -> int { lua_pushnil(L2); return 1; });
    lua_register(L, "GetVehicleUIIndicatorSeat", [](lua_State* L2) -> int { lua_pushnil(L2); return 1; });

    // Party leader functions
    lua_register(L, "GetPartyLeaderIndex", [](lua_State* L2) -> int {
        FWowLuaContext* Ctx = WowLuaApi::GetContext(L2);
        if (Ctx && Ctx->ConnectionManager)
        {
            const FWowGroupInfo& GroupInfo = Ctx->ConnectionManager->PacketHandler.GroupInfo;
            if (!GroupInfo.IsEmpty() && GroupInfo.LeaderGuid != 0)
            {
                // Find the leader in the members array (1-based indexing for Lua)
                for (int32 i = 0; i < GroupInfo.Members.Num(); ++i)
                {
                    if (GroupInfo.Members[i].Guid == GroupInfo.LeaderGuid)
                    {
                        lua_pushnumber(L2, i + 1); // Convert to 1-based
                        return 1;
                    }
                }
            }
        }
        lua_pushnumber(L2, 0); // Not in party or no leader
        return 1;
    });

    // Bank slot functions
    lua_register(L, "GetNumBankSlots", [](lua_State* L2) -> int {
        int32 PurchasedSlots = 0;
        FWowLuaContext* Ctx = WowLuaApi::GetContext(L2);
        if (Ctx && Ctx->ConnectionManager)
        {
            if (const FWowPlayerEntity* Player = Ctx->ConnectionManager->PacketHandler.EntityManager.GetLocalPlayer())
            {
                PurchasedSlots = Player->GetBankBagSlotCount();
            }
        }

        lua_pushnumber(L2, PurchasedSlots);
        lua_pushboolean(L2, PurchasedSlots >= 7);
        return 2;
    });

    // CreateFont function - creates a font object with frame metatable
    lua_register(L, "CreateFont", [](lua_State* L2) -> int {
        const char* fontName = luaL_optstring(L2, 1, "DefaultFont");

        // Create a font table with basic properties
        lua_newtable(L2);

        // Set font name
        lua_pushstring(L2, fontName);
        lua_setfield(L2, -2, "fontName");

        // Add basic font methods (stubs for now)
        lua_pushcfunction(L2, [](lua_State* L3) -> int {
            // SetFont(fontPath, size, flags)
            return 0;
        });
        lua_setfield(L2, -2, "SetFont");

        lua_pushcfunction(L2, [](lua_State* L3) -> int {
            // GetFont() -> fontPath, size, flags
            lua_pushstring(L3, "Fonts\\FRIZQT__.TTF");
            lua_pushnumber(L3, 12);
            lua_pushstring(L3, "");
            return 3;
        });
        lua_setfield(L2, -2, "GetFont");

        return 1;
    });

    // ── Functions needed by OnUpdate/OnEvent handlers (function="..." attribute) ──

    // Achievement system
    lua_register(L, "HasCompletedAnyAchievement", [](lua_State* L2) -> int {
        lua_pushboolean(L2, false);
        return 1;
    });
    lua_register(L, "GetAchievementInfo", [](lua_State* L2) -> int {
        // Returns: id, name, points, completed, month, day, year, description, flags, icon, rewardText, isGuild, wasEarnedByMe, earnedBy
        lua_pushnumber(L2, luaL_optnumber(L2, 1, 0));
        lua_pushstring(L2, "");
        lua_pushnumber(L2, 0);
        lua_pushboolean(L2, false);
        lua_pushnil(L2); lua_pushnil(L2); lua_pushnil(L2);
        lua_pushstring(L2, "");
        lua_pushnumber(L2, 0);
        lua_pushstring(L2, "Interface\\Icons\\INV_Misc_QuestionMark");
        lua_pushstring(L2, "");
        lua_pushboolean(L2, false);
        lua_pushboolean(L2, false);
        lua_pushnil(L2);
        return 14;
    });

    // Voice chat
    lua_register(L, "VoiceChat_IsRecordingLoopbackSound", [](lua_State* L2) -> int {
        lua_pushboolean(L2, false);
        return 1;
    });
    lua_register(L, "VoiceChat_IsPlayingLoopbackSound", [](lua_State* L2) -> int {
        lua_pushboolean(L2, false);
        return 1;
    });
    lua_register(L, "VoiceChat_GetCurrentMicrophoneSignalLevel", [](lua_State* L2) -> int {
        lua_pushnumber(L2, 0);
        return 1;
    });

    // Guild
    lua_register(L, "GuildControlGetNumRanks", [](lua_State* L2) -> int {
        lua_pushnumber(L2, 0);
        return 1;
    });
    lua_register(L, "GuildControlGetRankName", [](lua_State* L2) -> int {
        lua_pushstring(L2, "");
        return 1;
    });

    // World map
    lua_register(L, "UpdateWorldMapArrowFrames", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "PositionWorldMapArrowFrame", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "ShowWorldMapArrowFrame", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "HideWorldMapArrowFrame", [](lua_State* L2) -> int { return 0; });

    // PVP / Wintergrasp
    lua_register(L, "GetWintergraspWaitTime", [](lua_State* L2) -> int {
        lua_pushnumber(L2, 0);
        return 1;
    });
    lua_register(L, "CanQueueForWintergrasp", [](lua_State* L2) -> int {
        lua_pushboolean(L2, false);
        return 1;
    });

    // PVP battlefield
    lua_register(L, "GetNumBattlefieldPositions", [](lua_State* L2) -> int {
        lua_pushnumber(L2, 0);
        return 1;
    });
    lua_register(L, "GetBattlefieldPosition", [](lua_State* L2) -> int {
        // Returns: x, y
        lua_pushnumber(L2, 0);
        lua_pushnumber(L2, 0);
        return 2;
    });
    lua_register(L, "GetNumBattlefieldFlagPositions", [](lua_State* L2) -> int {
        lua_pushnumber(L2, 0);
        return 1;
    });
    lua_register(L, "GetBattlefieldFlagPosition", [](lua_State* L2) -> int {
        lua_pushnumber(L2, 0);
        lua_pushnumber(L2, 0);
        lua_pushstring(L2, "");
        return 3;
    });
    lua_register(L, "GetCorpseMapPosition", [](lua_State* L2) -> int {
        lua_pushnumber(L2, 0);
        lua_pushnumber(L2, 0);
        return 2;
    });
    lua_register(L, "GetDeathReleasePosition", [](lua_State* L2) -> int {
        lua_pushnumber(L2, 0);
        lua_pushnumber(L2, 0);
        return 2;
    });
    lua_register(L, "GetCurrentMapContinent", [](lua_State* L2) -> int {
        lua_pushnumber(L2, 0);
        return 1;
    });
    lua_register(L, "GetCurrentMapZone", [](lua_State* L2) -> int {
        lua_pushnumber(L2, 0);
        return 1;
    });

    // Help and GM ticket system
    WowLuaHelp::RegisterWowLuaHelpApi(L);
    WowLuaTickets::Register(L);
    lua_register(L, "GMEuropaBugsEnabled", [](lua_State* L2) -> int {
        lua_pushboolean(L2, false);
        return 1;
    });

    // Voice system
    lua_register(L, "GetVoiceStatus", [](lua_State* L2) -> int {
        // Returns: isEnabled, isTalking
        lua_pushboolean(L2, false);
        lua_pushboolean(L2, false);
        return 2;
    });
    lua_register(L, "GetMuteStatus", [](lua_State* L2) -> int {
        lua_pushboolean(L2, false);
        return 1;
    });
    lua_register(L, "UnitIsTalking", [](lua_State* L2) -> int {
        lua_pushboolean(L2, false);
        return 1;
    });
    lua_register(L, "UnitIsMuted", [](lua_State* L2) -> int {
        lua_pushboolean(L2, false);
        return 1;
    });

    // Spell targeting
    lua_register(L, "SpellIsTargeting", [](lua_State* L2) -> int {
        lua_pushboolean(L2, false);
        return 1;
    });
    lua_register(L, "SpellStopTargeting", [](lua_State* L2) -> int { return 0; });
    lua_register(L, "SpellStopCasting", [](lua_State* L2) -> int { return 0; });

    // Unit state queries
    lua_register(L, "UnitIsCorpse", [](lua_State* L2) -> int {
        lua_pushboolean(L2, false);
        return 1;
    });
    lua_register(L, "UnitIsGhost", [](lua_State* L2) -> int {
        lua_pushboolean(L2, false);
        return 1;
    });
    lua_register(L, "UnitIsDeadOrGhost", [](lua_State* L2) -> int {
        FWowEntity* Entity = ResolveUnit(L2);
        if (Entity && Entity->IsUnit()) {
            const FWowUnitEntity* Unit = static_cast<const FWowUnitEntity*>(Entity);
            lua_pushboolean(L2, Unit->IsDead());
        } else {
            lua_pushboolean(L2, false);
        }
        return 1;
    });


    UE_LOG(LogWowLuaStub, Log, TEXT("Registered WoW Lua API (~400+ functions, entity-backed unit API, FrameXML-ready)"));
}

#else
const FAuraInfo* WowLuaApi::FindUnitAura(lua_State*,int32,const char*) { return nullptr; }
void WowLuaApi::RegisterStubs(lua_State*) {}
void WowLuaApi::UpdateChatLanguages(lua_State*) {}
void WowLuaApi::SetAddonLoaderContext(FMpqManager*, FWowLuaVM&) {}
bool WowLuaApi::IsAddonEnabled(lua_State*, const FString&, bool bEnabledByDefault) { return bEnabledByDefault; }
#endif
