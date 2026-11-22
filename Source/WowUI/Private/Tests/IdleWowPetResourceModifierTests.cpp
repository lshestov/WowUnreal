#include "Misc/AutomationTest.h"
#include "UObject/StrongObjectPtr.h"
#include "WowConnectionManager.h"
#include "WowLuaVM.h"
#include "../LuaApi/LuaApiRegistry.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowPetResourceModifiers, "WowUnreal.Hud.PetResourceModifiers",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowPetResourceModifiers::RunTest(const FString&)
{
    FWowLuaVM Lua;
    Lua.Initialize();
    FWowLuaContext Context;
    const TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    auto& Handler = Connection->PacketHandler;
    auto& Entities = Handler.EntityManager;
    Context.ConnectionManager = Connection.Get();
    Context.EntityManager = &Entities;
    WowLuaApi::SetContext(Lua.GetState(), &Context);

    Entities.LocalPlayerGuid = 7;
    auto& Owner = Entities.PromoteToTyped(7, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    Owner.SetField(UnitField::BYTES_0, 9u << 8);
    Owner.SetField(UnitField::SUMMON, 8);
    auto& Pet = Entities.PromoteToTyped(8, WowTypeMask::OBJECT | WowTypeMask::UNIT);
    Pet.Entry = 416;
    Pet.SetField(UnitField::CREATEDBY, 7);
    Pet.SetField(UnitField::PETNUMBER, 1);
    TestTrue(TEXT("Missing record and unknown unit return numeric zero, like the stock scripts"), Lua.ExecuteString(TEXT(
        "assert(GetUnitHealthModifier('pet')==0 and GetUnitPowerModifier('pet')==0 and GetUnitHealthModifier('missing')==0)")));

    auto& Details = Handler.CreatureQueryDetails.FindOrAdd(416);
    Details.HealthModifier = .75f;
    Details.ManaModifier = 1.25f;
    TestTrue(TEXT("Warlock pet uses the received health and mana multipliers independently"), Lua.ExecuteString(TEXT(
        "assert(GetUnitHealthModifier('pet')==.75 and GetUnitPowerModifier('pet')==1.25)")));
    Owner.SetField(UnitField::BYTES_0, 3u << 8);
    TestTrue(TEXT("Hunter-owned pet reports one even with a different creature multiplier"), Lua.ExecuteString(TEXT(
        "assert(GetUnitHealthModifier('pet')==1 and GetUnitPowerModifier('pet')==1)")));
    Pet.SetField(UnitField::PETNUMBER, 0);
    TestTrue(TEXT("A creature without PETNUMBER cannot expose pet modifiers"), Lua.ExecuteString(TEXT(
        "assert(GetUnitHealthModifier('pet')==0 and GetUnitPowerModifier('pet')==0)")));
    WowLuaApi::ClearContext(Lua.GetState());
    return true;
}

#endif
