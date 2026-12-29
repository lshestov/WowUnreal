#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/ScopeExit.h"
#include "Formats/Dbc/DbcStore.h"
#include "Mpq/MpqManager.h"
#include "UObject/StrongObjectPtr.h"
#include "WowConnectionManager.h"
#include "WowLuaVM.h"
#include "../LuaApi/LuaApiRegistry.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudSpellInfo, "WowUnreal.Hud.SpellInfo",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FHudSpellInfo::RunTest(const FString&)
{
    auto& Dbc = FDbcStore::Get();
    if (!Dbc.IsLoaded() || !Dbc.IsDeferredLoaded())
    {
        FString Path;
        FMpqManager Mpq;
        if (!TestTrue(TEXT("Load the original spell, casting-time and range records"),
            FParse::Value(FCommandLine::Get(), TEXT("wowdata="), Path) && Mpq.Initialize(Path))) return false;
        if (!Dbc.IsLoaded()) Dbc.LoadAll(Mpq);
        if (!Dbc.IsDeferredLoaded()) Dbc.LoadDeferred(Mpq);
    }
    FWowLuaVM Lua;
    if (!Lua.Initialize()) return false;
    const TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    auto& Packets = Connection->PacketHandler;
    auto& Entities = Packets.EntityManager;
    FWowLuaContext Context;
    Context.ConnectionManager = Connection.Get();
    Context.EntityManager = &Entities;
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT { WowLuaApi::ClearContext(Lua.GetState()); };
    TestTrue(TEXT("Without a caster the result ends after cast time. Unknown IDs return no values."), Lua.ExecuteString(TEXT(R"LUA(
        local name,rank,icon,cost,perSecond,power,cast=GetSpellInfo(116)
        assert(select('#',GetSpellInfo(116))==7 and name=='Frostbolt' and type(rank)=='string' and #icon>0)
        assert(cost==4294967295 and perSecond==false and power==0 and cast==1500)
        assert(select('#',GetSpellInfo(99999999))==0 and select('#',GetSpellInfo('Missing Spell'))==0)
    )LUA")));

    Entities.LocalPlayerGuid = 1;
    auto& Player = Entities.PromoteToTyped(1, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    Player.SetField(UnitField::BYTES_0, 1u | (8u << 8));
    Player.SetField(UnitField::LEVEL, 12);
    Player.SetField(UnitField::BASE_MANA, 1000);
    Player.SetField(UnitField::POWER_COST_MODIFIER + 4, 10);
    Player.SetField(UnitField::POWER_COST_MULTIPLIER + 4, 0x3f000000); // +50% frost power cost.
    Player.SetField(UnitField::MOD_CAST_SPEED, 0x3f400000); // 75% of the base cast time.
    Packets.KnownSpells.Add(116);
    Packets.HandlePacket(WowOpcode::SMSG_SET_FLAT_SPELL_MODIFIER, {5, 14, 0xfb, 0xff, 0xff, 0xff});
    Packets.HandlePacket(WowOpcode::SMSG_SET_PCT_SPELL_MODIFIER, {5, 14, 20, 0, 0, 0});
    Packets.HandlePacket(WowOpcode::SMSG_SET_FLAT_SPELL_MODIFIER, {5, 10, 0x9c, 0xff, 0xff, 0xff});
    Packets.HandlePacket(WowOpcode::SMSG_SET_PCT_SPELL_MODIFIER, {5, 10, 0xec, 0xff, 0xff, 0xff});
    Packets.HandlePacket(WowOpcode::SMSG_SET_FLAT_SPELL_MODIFIER, {5, 5, 5, 0, 0, 0});
    Packets.HandlePacket(WowOpcode::SMSG_SET_PCT_SPELL_MODIFIER, {5, 5, 20, 0, 0, 0});
    TestTrue(TEXT("Frostbolt cost, cast time and max range use independent modifier operations and original positions"), Lua.ExecuteString(TEXT(R"LUA(
        local name,rank,icon,cost,perSecond,power,cast,min,max=GetSpellInfo(116)
        assert(select('#',GetSpellInfo(116))==9 and name=='Frostbolt' and type(rank)=='string' and #icon>0)
        assert(cost==120 and perSecond==false and power==0 and cast==840 and min==0 and max==42)
        local slot=assert(FindSpellBookSlotByID(116)); assert(select(7,GetSpellInfo(slot,'spell'))==840)
        assert(select(4,GetSpellInfo('Frostbolt'))==120 and select(9,GetSpellInfo('Frostbolt'))==42)
        assert(select(4,GetSpellInfo(78))==15 and select(6,GetSpellInfo(78))==1 and select(9,GetSpellInfo(78))==0)
    )LUA")));

    Player.SetField(UnitField::BYTES_0, 1u | (9u << 8));
    Packets.HandlePacket(WowOpcode::SMSG_SET_FLAT_SPELL_MODIFIER, {24, 14, 100, 0, 0, 0});
    Packets.HandlePacket(WowOpcode::SMSG_SET_PCT_SPELL_MODIFIER, {24, 14, 100, 0, 0, 0});
    TestTrue(TEXT("Health Funnel reports a signed health resource and percentage-only per-second cost"), Lua.ExecuteString(TEXT(R"LUA(
        local name,rank,icon,cost,perSecond,power,cast=GetSpellInfo(755)
        assert(name=='Health Funnel' and cost==10 and perSecond==true and power==-2 and cast==0)
    )LUA")));

    Packets.PetActionBar.KnownSpells.Add(3110);
    TestTrue(TEXT("A cached spell list without an active pet bar exposes no visible spellbook slots"),
        Lua.ExecuteString(TEXT("assert(not GetSpellInfo(1,'pet'))")));
    Player.SetField(UnitField::SUMMON, 2);
    Packets.PetActionBar.PetGuid = 2;
    auto& Pet = Entities.PromoteToTyped(2, WowTypeMask::OBJECT | WowTypeMask::UNIT);
    Pet.SetField(UnitField::LEVEL, 1);
    TestTrue(TEXT("The pet spellbook uses the actual pet rather than the owning player"), Lua.ExecuteString(TEXT(R"LUA(
        local name,rank,icon,cost,perSecond,power,cast,min,max=GetSpellInfo(1,'pet')
        assert(select('#',GetSpellInfo(1,'pet'))==9 and name=='Firebolt' and cost==10 and perSecond==false)
        assert(power==0 and cast==2000 and min==0 and max==30)
    )LUA")));
    return true;
}
#endif
