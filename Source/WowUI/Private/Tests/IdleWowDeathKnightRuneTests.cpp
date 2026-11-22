#include "Misc/AutomationTest.h"
#include "UObject/StrongObjectPtr.h"
#include "WowConnectionManager.h"
#include "WowLuaVM.h"
#include "Formats/Dbc/DbcStore.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Mpq/MpqManager.h"
#include "../LuaApi/LuaApiRegistry.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowDeathKnightRuneUi, "WowUnreal.Hud.DeathKnightRunes",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowDeathKnightRuneUi::RunTest(const FString&)
{
    FWowLuaVM Lua;
    Lua.Initialize();
    FWowLuaContext Context;
    const TStrongObjectPtr<UWowConnectionManager> Net(NewObject<UWowConnectionManager>());
    auto& Handler=Net->PacketHandler;
    Context.ConnectionManager=Net.Get();
    Context.EntityManager=&Handler.EntityManager;
    WowLuaApi::SetContext(Lua.GetState(),&Context);
    Handler.EntityManager.LocalPlayerGuid=1;
    auto& Player=Handler.EntityManager.PromoteToTyped(1,WowTypeMask::OBJECT|WowTypeMask::UNIT|WowTypeMask::PLAYER);
    const float Rate=.125f;
    uint32 RawRate;
    FMemory::Memcpy(&RawRate,&Rate,sizeof(Rate));
    for (uint8 Type=0;Type<4;++Type) Player.SetField(PlayerField::RUNE_REGEN_1+Type,RawRate);
    TestTrue(TEXT("The six stock slots expose their original layout and ready boolean"),
        Lua.ExecuteString(TEXT("for i=1,6 do local s,d,r=GetRuneCooldown(i); assert(s==0 and d==8 and r==true and GetRuneCount(i)==1 and GetRuneType(i)==math.ceil(i/2)) end")));
    Handler.HandlePacket(WowOpcode::SMSG_RESYNC_RUNES,{2,0,0,0,3,0,0,255});
    TestTrue(TEXT("UI reads converted type, a real start time, rate-derived duration and depletion"),
        Lua.ExecuteString(TEXT("local s,d,r=GetRuneCooldown(1); assert(s>0 and s<=GetTime() and d==8 and r==false and GetRuneCount(1)==0 and GetRuneType(1)==4 and GetRuneType(3)==nil)")));
    Handler.UpdateRuneTimers(FPlatformTime::Seconds()+9);
    TestTrue(TEXT("At completion stock Lua sees ready and zero start time"),
        Lua.ExecuteString(TEXT("local s,d,r=GetRuneCooldown(1); assert(s==0 and d==8 and r==true and GetRuneCount(1)==1)")));
    WowLuaApi::ClearContext(Lua.GetState());
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowDeathKnightRuneUsability, "WowUnreal.Hud.DeathKnightRuneUsability",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowDeathKnightRuneUsability::RunTest(const FString&)
{
    FString DataPath;
    FMpqManager Mpq;
    if (!FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath) || !Mpq.Initialize(DataPath))
    {
        AddError(TEXT("Supply -wowdata=<original Data directory>"));
        return false;
    }
    if (!FDbcStore::Get().IsLoaded()) FDbcStore::Get().LoadAll(Mpq);
    const auto& Spells = FDbcStore::Get().Spells();
    const auto* IcyTouch = Spells.GetById(45477);
    const auto* DeathAndDecay = Spells.GetById(43265);
    const auto* FrostCost = IcyTouch ? Spells.GetRuneCost(IcyTouch->RuneCostId) : nullptr;
    const auto* MixedCost = DeathAndDecay ? Spells.GetRuneCost(DeathAndDecay->RuneCostId) : nullptr;
    if (!TestTrue(TEXT("Original cost rows distinguish frost-only from blood, unholy, and frost"),
        FrostCost && FrostCost->Frost == 1 && !FrostCost->Blood && !FrostCost->Unholy
        && MixedCost && MixedCost->Frost == 1 && MixedCost->Blood == 1 && MixedCost->Unholy == 1)) return false;

    FWowLuaVM Lua;
    Lua.Initialize();
    FWowLuaContext Context;
    const TStrongObjectPtr<UWowConnectionManager> Net(NewObject<UWowConnectionManager>());
    auto& Handler = Net->PacketHandler;
    Context.ConnectionManager = Net.Get();
    Context.EntityManager = &Handler.EntityManager;
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    Handler.KnownSpells.Append({45477, 43265});
    Handler.ActionButtons = {45477, 43265};
    Handler.EntityManager.LocalPlayerGuid = 1;
    auto& Player = Handler.EntityManager.PromoteToTyped(1, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    Player.SetField(UnitField::BYTES_0, (5u << 24) | (6u << 8) | 1u);
    const float Rate = .125f;
    uint32 RawRate;
    FMemory::Memcpy(&RawRate, &Rate, sizeof(Rate));
    for (int32 Type = 0; Type < 4; ++Type) Player.SetField(PlayerField::RUNE_REGEN_1 + Type, RawRate);

    TestTrue(TEXT("Ready spell book and bound action share the DBC frost cost"), Lua.ExecuteString(TEXT(
        "local name=GetSpellInfo(45477); assert(name and IsUsableSpell(name) and IsUsableAction(1) and IsUsableAction(2))")));
    Handler.HandlePacket(WowOpcode::SMSG_RESYNC_RUNES, {6,0,0,0,0,255,0,255,1,255,1,255,2,0,2,0});
    TestTrue(TEXT("Both spent frost runes disable the spell and action with the resource-short flag"), Lua.ExecuteString(TEXT(
        "local usable,low=IsUsableSpell(GetSpellInfo(45477)); local action,actionLow=IsUsableAction(1); "
        "assert(not usable and low and not action and actionLow and not IsUsableAction(2))")));
    Handler.HandlePacket(WowOpcode::SMSG_CONVERT_RUNE, {1,3});
    TestTrue(TEXT("One ready death rune substitutes for one missing frost"), Lua.ExecuteString(TEXT(
        "assert(IsUsableSpell(45477) and IsUsableAction(1) and IsUsableAction(2))")));
    Handler.HandlePacket(WowOpcode::SMSG_RESYNC_RUNES, {6,0,0,0,0,0,3,255,1,0,1,0,2,0,2,0});
    TestTrue(TEXT("One death rune cannot cover missing blood, unholy, and frost at once"), Lua.ExecuteString(TEXT(
        "assert(IsUsableAction(1)); local usable,low=IsUsableAction(2); assert(not usable and low)")));
    Handler.UpdateRuneTimers(FPlatformTime::Seconds() + 9);
    TestTrue(TEXT("Regeneration restores both spells without recasting or changing slots"), Lua.ExecuteString(TEXT(
        "assert(IsUsableSpell(45477) and IsUsableSpell(43265) and IsUsableAction(1) and IsUsableAction(2))")));
    WowLuaApi::ClearContext(Lua.GetState());
    return true;
}
#endif
