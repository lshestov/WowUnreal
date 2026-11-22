#include "LuaApiRegistry.h"
#include "Formats/Dbc/DbcStore.h"
#include "WowConnectionManager.h"
#include "WowEventSystem.h"

#if __has_include("lua.h")
extern "C" {
#include "lua.h"
#include "lauxlib.h"
}

enum class EWowWhoSort : uint8 { Zone, Level, Class, Group, Name, Race, Guild };

struct FWowWhoUiView
{
    struct FSort { EWowWhoSort Field; bool bReverse = false; };
    TArray<FSort> Sort = {
        {EWowWhoSort::Zone}, {EWowWhoSort::Level}, {EWowWhoSort::Class}, {EWowWhoSort::Group},
        {EWowWhoSort::Name}, {EWowWhoSort::Race}, {EWowWhoSort::Guild}
    };
    TArray<FWowPacketHandler::FWhoRow> Rows;
    uint32 Revision = 0;
    uint32 Total = 0;
    uint64 PlayerGuid = 0;
    bool bToUI = false;
};

namespace
{
using FWhoRow = FWowPacketHandler::FWhoRow;
using FWhoQuery = FWowPacketHandler::FWhoQuery;
constexpr int32 MaxZones = 10;
constexpr int32 MaxKeywords = 4;

FString WhoText(lua_State* L, const char* Key, const TCHAR* Fallback = TEXT(""))
{
    lua_getglobal(L, Key);
    const FString Text = lua_isstring(L, -1) ? UTF8_TO_TCHAR(lua_tostring(L, -1)) : Fallback;
    lua_pop(L, 1);
    return Text;
}

void PushWhoText(lua_State* L, const FString& Text)
{
    lua_pushstring(L, TCHAR_TO_UTF8(*Text));
}

FWowPacketHandler* WhoPackets(lua_State* L)
{
    auto* C = WowLuaApi::GetContext(L);
    return C && C->ConnectionManager ? &C->ConnectionManager->PacketHandler : nullptr;
}

FWowWhoUiView* WhoView(lua_State* L)
{
    auto* C = WowLuaApi::GetContext(L);
    if (!C) return nullptr;
    if (!C->WhoUi) C->WhoUi = MakeShared<FWowWhoUiView>();
    return C->WhoUi.Get();
}

FString WhoClassToken(uint32 Class)
{
    return Class <= MAX_uint8 ? FDbcStore::Get().CharacterCreation().ClassToken(uint8(Class)) : FString();
}

FString WhoClassName(uint32 Class)
{
    return Class <= MAX_uint8 ? FDbcStore::Get().CharacterCreation().ClassName(uint8(Class)) : FString();
}

FString LocalizedWhoClass(lua_State* L, uint32 Class, bool bFemale)
{
    const FString Token = WhoClassToken(Class);
    lua_getglobal(L, bFemale ? "LOCALIZED_CLASS_NAMES_FEMALE" : "LOCALIZED_CLASS_NAMES_MALE");
    FString Name;
    if (!Token.IsEmpty() && lua_istable(L, -1))
    {
        lua_getfield(L, -1, TCHAR_TO_UTF8(*Token));
        if (lua_isstring(L, -1)) Name = UTF8_TO_TCHAR(lua_tostring(L, -1));
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
    return Name.IsEmpty() ? WhoClassName(Class) : Name;
}

FString WhoRaceName(uint32 Id, bool bLocalizedGender = false, uint8 Gender = 0)
{
    if (const auto* Race = FDbcStore::Get().ChrRaces().GetById(Id))
    {
        const auto& Display = Gender == 1 ? Race->FemaleName : Race->MaleName;
        return bLocalizedGender && !Display.IsEmpty() ? Display : Race->Name;
    }
    return {};
}

FString WhoZoneName(uint32 Id)
{
    const auto* Zone = FDbcStore::Get().AreaTable().GetById(Id);
    return Zone ? Zone->Name : FString();
}

FString WhoDisplayText(lua_State* L, FString Text)
{
    return Text.IsEmpty() ? WhoText(L, "UNKNOWN", TEXT("Unknown")) : Text;
}

bool IsWhoNumber(const FString& Text)
{
    if (Text.IsEmpty()) return false;
    for (const TCHAR Ch : Text) if (Ch < '0' || Ch > '9') return false;
    return true;
}

uint32 WhoLevel(const FString& Number)
{
    return uint32(FMath::Min<uint64>(FCString::Strtoui64(*Number, nullptr, 10), MAX_uint32));
}

bool ParseWhoLevel(const FString& Word, FWhoQuery& Query)
{
    if (IsWhoNumber(Word))
    {
        Query.MinLevel = Query.MaxLevel = WhoLevel(Word);
        return true;
    }
    FString Lower, Upper;
    if (!Word.Split(TEXT("-"), &Lower, &Upper) || (Lower.IsEmpty() && Upper.IsEmpty())
        || (!Lower.IsEmpty() && !IsWhoNumber(Lower)) || (!Upper.IsEmpty() && !IsWhoNumber(Upper))) return false;
    if (!Lower.IsEmpty()) Query.MinLevel = WhoLevel(Lower);
    Query.MaxLevel = Upper.IsEmpty() ? 100u : WhoLevel(Upper);
    return true;
}

FWhoQuery ParseWhoFilter(lua_State* L, const FString& Filter)
{
    const FString NameTag = WhoText(L, "WHO_TAG_NAME", TEXT("n-"));
    const FString GuildTag = WhoText(L, "WHO_TAG_GUILD", TEXT("g-"));
    const FString ZoneTag = WhoText(L, "WHO_TAG_ZONE", TEXT("z-"));
    const FString RaceTag = WhoText(L, "WHO_TAG_RACE", TEXT("r-"));
    const FString ClassTag = WhoText(L, "WHO_TAG_CLASS", TEXT("c-"));
    enum class ETag : uint8 { Name, Guild, Zone, Race, Class, None };
    auto FindTag = [&](FString& Word)
    {
        const FString* Tags[] = {&NameTag, &GuildTag, &ZoneTag, &RaceTag, &ClassTag};
        for (int32 Index = 0; Index < UE_ARRAY_COUNT(Tags); ++Index)
            if (!Tags[Index]->IsEmpty() && Word.RemoveFromStart(*Tags[Index], ESearchCase::IgnoreCase)) return ETag(Index);
        return ETag::None;
    };

    FWhoQuery Query;
    const auto& Dbc = FDbcStore::Get();
    bool bRaceTagged = false, bClassTagged = false;
    auto ParseWord = [&](FString Word)
    {
        switch (FindTag(Word))
        {
        case ETag::Name:
            Query.Name = MoveTemp(Word);
            break;
        case ETag::Guild:
            Query.Guild = MoveTemp(Word);
            break;
        case ETag::Zone:
            for (const auto& Area : Dbc.AreaTable().GetAll())
            {
                if (Query.Zones.Num() == MaxZones) break;
                if (!Area.ParentAreaID && (Word.IsEmpty() || Area.Name.Contains(Word, ESearchCase::IgnoreCase)))
                    Query.Zones.AddUnique(Area.ID);
            }
            if (Query.Zones.IsEmpty()) Query.Zones.Add(0);
            break;
        case ETag::Race:
            if (!bRaceTagged) { Query.RaceMask = 0; bRaceTagged = true; }
            for (const auto& Race : Dbc.ChrRaces().GetAll())
                if (Race.ID < 32 && (Word.IsEmpty() || Race.Name.Contains(Word, ESearchCase::IgnoreCase)
                    || Race.MaleName.Contains(Word, ESearchCase::IgnoreCase) || Race.FemaleName.Contains(Word, ESearchCase::IgnoreCase)))
                    Query.RaceMask |= 1u << Race.ID;
            break;
        case ETag::Class:
            if (!bClassTagged) { Query.ClassMask = 0; bClassTagged = true; }
            for (uint32 Class = 1; Class < 32; ++Class)
            {
                const FString Base = WhoClassName(Class);
                if (!Base.IsEmpty() && (Word.IsEmpty() || Base.Contains(Word, ESearchCase::IgnoreCase)
                    || LocalizedWhoClass(L, Class, false).Contains(Word, ESearchCase::IgnoreCase)
                    || LocalizedWhoClass(L, Class, true).Contains(Word, ESearchCase::IgnoreCase)))
                    Query.ClassMask |= 1u << Class;
            }
            break;
        case ETag::None:
            if (!ParseWhoLevel(Word, Query)) Query.Words.Add(MoveTemp(Word));
            break;
        }
    };

    FString Word;
    bool bQuoted = false;
    for (const TCHAR Ch : Filter)
    {
        if (Ch == '"') bQuoted = !bQuoted;
        else if (!bQuoted && FChar::IsWhitespace(Ch))
        {
            if (Word.IsEmpty()) continue;
            ParseWord(MoveTemp(Word));
            Word.Reset();
            if (Query.Words.Num() == MaxKeywords) return Query;
        }
        else Word.AppendChar(Ch);
    }
    if (!bQuoted && !Word.IsEmpty()) ParseWord(MoveTemp(Word));
    return Query;
}

int32 CompareWho(const FWhoRow& A, const FWhoRow& B, EWowWhoSort Field)
{
    switch (Field)
    {
    case EWowWhoSort::Zone: return WhoZoneName(A.Zone).Compare(WhoZoneName(B.Zone), ESearchCase::IgnoreCase);
    case EWowWhoSort::Level: return A.Level == B.Level ? 0 : A.Level < B.Level ? -1 : 1;
    case EWowWhoSort::Class: return WhoClassName(A.Class).Compare(WhoClassName(B.Class), ESearchCase::IgnoreCase);
    case EWowWhoSort::Name: return A.Name.Compare(B.Name, ESearchCase::IgnoreCase);
    case EWowWhoSort::Race: return WhoRaceName(A.Race).Compare(WhoRaceName(B.Race), ESearchCase::IgnoreCase);
    case EWowWhoSort::Guild: return A.Guild.Compare(B.Guild, ESearchCase::IgnoreCase);
    case EWowWhoSort::Group: return 0; // The Wrath opcode supplies no group value.
    }
    return 0;
}

void SortWhoRows(FWowWhoUiView& View)
{
    View.Rows.StableSort([&](const auto& A, const auto& B)
    {
        for (const auto& Sort : View.Sort)
            if (const int32 Result = CompareWho(A, B, Sort.Field)) return Sort.bReverse ? Result > 0 : Result < 0;
        return false;
    });
}

bool RefreshWhoRows(FWowWhoUiView& View, const FWowPacketHandler& Packets)
{
    if (View.Revision == Packets.WhoRevision && View.PlayerGuid == Packets.EntityManager.LocalPlayerGuid) return false;
    View.Revision = Packets.WhoRevision;
    View.PlayerGuid = Packets.EntityManager.LocalPlayerGuid;
    View.Rows = Packets.WhoResults;
    View.Total = Packets.WhoTotal;
    SortWhoRows(View);
    return true;
}

FString WhoChatRow(lua_State* L, const FWhoRow& Row)
{
    const bool bGuild = !Row.Guild.IsEmpty();
    const FString Format = WhoText(L, bGuild ? "WHO_LIST_GUILD_FORMAT" : "WHO_LIST_FORMAT",
        bGuild ? TEXT("|Hplayer:%s|h[%s]|h: Level %d %s %s <%s> - %s") : TEXT("|Hplayer:%s|h[%s]|h: Level %d %s %s - %s"));
    lua_getglobal(L, "format");
    if (!lua_isfunction(L, -1)) { lua_pop(L, 1); return {}; }
    PushWhoText(L, Format);
    PushWhoText(L, Row.Name);
    PushWhoText(L, Row.Name);
    lua_pushinteger(L, Row.Level);
    PushWhoText(L, WhoDisplayText(L, WhoRaceName(Row.Race, true, Row.Gender)));
    PushWhoText(L, WhoDisplayText(L, LocalizedWhoClass(L, Row.Class, Row.Gender == 1)));
    if (bGuild) PushWhoText(L, Row.Guild);
    PushWhoText(L, WhoDisplayText(L, WhoZoneName(Row.Zone)));
    const int32 CallStatus = lua_pcall(L, bGuild ? 8 : 7, 1, 0);
    const FString Text = !CallStatus && lua_isstring(L, -1) ? UTF8_TO_TCHAR(lua_tostring(L, -1)) : TEXT("");
    lua_pop(L, 1);
    return Text;
}

FString WhoChatTotal(lua_State* L, uint32 Total)
{
    FString Text = WhoText(L, "WHO_NUM_RESULTS", TEXT("%d |4player:players; total"));
    const int32 Open = Text.Find(TEXT("|4"));
    if (Open != INDEX_NONE)
    {
        FString Singular, PluralAndTail, Plural, Tail;
        if (Text.Mid(Open + 2).Split(TEXT(":"), &Singular, &PluralAndTail)
            && PluralAndTail.Split(TEXT(";"), &Plural, &Tail))
            Text = Text.Left(Open) + (Total == 1 ? Singular : Plural) + Tail;
    }
    return Text.Replace(TEXT("%d"), *LexToString(Total));
}
}

void WowLuaApi::RegisterWhoApi(lua_State* L)
{
    lua_register(L, "SendWho", [](lua_State* S)
    {
        const FString Filter = UTF8_TO_TCHAR(luaL_checkstring(S, 1));
        if (auto* H = WhoPackets(S); H && H->EntityManager.GetLocalPlayer())
            H->SendWhoQuery(ParseWhoFilter(S, Filter.Left(127)));
        return 0;
    });
    lua_register(L, "SetWhoToUI", [](lua_State* S)
    {
        if (auto* View = WhoView(S))
            View->bToUI = lua_isnumber(S, 1) ? lua_tonumber(S, 1) != 0 : lua_toboolean(S, 1) != 0;
        return 0;
    });
    lua_register(L, "GetNumWhoResults", [](lua_State* S)
    {
        const auto* View = WhoView(S);
        lua_pushinteger(S, View ? View->Rows.Num() : 0);
        lua_pushinteger(S, View ? View->Total : 0);
        return 2;
    });
    lua_register(L, "GetWhoInfo", [](lua_State* S)
    {
        const int32 Index = luaL_checkinteger(S, 1) - 1;
        const auto* View = WhoView(S);
        const auto* Row = View && View->Rows.IsValidIndex(Index) ? &View->Rows[Index] : nullptr;
        if (Row)
        {
            PushWhoText(S, Row->Name);
            PushWhoText(S, Row->Guild);
            lua_pushinteger(S, Row->Level);
            PushWhoText(S, WhoDisplayText(S, WhoRaceName(Row->Race, true, Row->Gender)));
            PushWhoText(S, WhoDisplayText(S, LocalizedWhoClass(S, Row->Class, Row->Gender == 1)));
            PushWhoText(S, WhoDisplayText(S, WhoZoneName(Row->Zone)));
            const FString Token = WhoClassToken(Row->Class);
            if (Token.IsEmpty()) lua_pushnil(S); else PushWhoText(S, Token.ToUpper());
        }
        else
        {
            lua_pushnil(S); lua_pushnil(S); lua_pushinteger(S, 0);
            lua_pushnil(S); lua_pushnil(S); lua_pushnil(S); lua_pushnil(S);
        }
        return 7;
    });
    lua_register(L, "SortWho", ([](lua_State* S)
    {
        const FString Name = UTF8_TO_TCHAR(luaL_checkstring(S, 1));
        auto* View = WhoView(S);
        if (!View) return 0;
        static constexpr const TCHAR* Fields[] = {TEXT("zone"), TEXT("level"), TEXT("class"), TEXT("group"),
            TEXT("name"), TEXT("race"), TEXT("guild")};
        EWowWhoSort Field = EWowWhoSort::Name;
        for (uint8 Index = 0; Index < UE_ARRAY_COUNT(Fields); ++Index)
            if (Name.Equals(Fields[Index], ESearchCase::IgnoreCase)) { Field = EWowWhoSort(Index); break; }
        const int32 Index = View->Sort.IndexOfByPredicate([Field](const auto& Order) { return Order.Field == Field; });
        if (Index != INDEX_NONE)
        {
            auto Order = View->Sort[Index];
            if (Index == 0) Order.bReverse = !Order.bReverse;
            View->Sort.RemoveAt(Index);
            View->Sort.Insert(Order, 0);
        }
        SortWhoRows(*View);
        if (auto* C = GetContext(S); C && C->EventSystem) C->EventSystem->FireEvent(TEXT("WHO_LIST_UPDATE"));
        return 0;
    }));
}

void WowLuaApi::UpdateWhoState(lua_State* L)
{
    auto* C = GetContext(L);
    const auto* H = WhoPackets(L);
    auto* View = WhoView(L);
    if (!C || !H || !View || !RefreshWhoRows(*View, *H) || !C->EventSystem) return;
    if (!View->Revision) return;
    const int32 ChatLimit = GetUiPreference(L, TEXT("cvar_wholistlimit"), 3);
    if (View->bToUI || (ChatLimit >= 0 && View->Rows.Num() > ChatLimit))
    {
        C->EventSystem->FireEvent(TEXT("WHO_LIST_UPDATE"));
        return;
    }
    for (const auto& Row : H->WhoResults)
    {
        const FString Text = WhoChatRow(L, Row);
        if (!Text.IsEmpty()) C->EventSystem->FireChatMessage(0, 0, 0, FString(), Text, FString());
    }
    C->EventSystem->FireChatMessage(0, 0, 0, FString(), WhoChatTotal(L, View->Total), FString());
}
#else
void WowLuaApi::RegisterWhoApi(lua_State*) {}
void WowLuaApi::UpdateWhoState(lua_State*) {}
#endif
