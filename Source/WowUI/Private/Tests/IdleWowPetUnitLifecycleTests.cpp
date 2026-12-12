#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "UObject/StrongObjectPtr.h"
#include "WowConnectionManager.h"
#include "WowLuaVM.h"
#include "../LuaApi/LuaApiRegistry.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowPetUnitLifecycleTest, "WowUnreal.Hud.PetUnitLifecycle",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowPetUnitLifecycleTest::RunTest(const FString&)
{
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

    constexpr uint64 PlayerGuid = 7, PetGuid = 8, CharmGuid = 9;
    Entities.LocalPlayerGuid = PlayerGuid;
    auto& Player = Entities.PromoteToTyped(PlayerGuid, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    Player.SetField(UnitField::SUMMON, uint32(PetGuid));
    Packets.CreatureNameCache.Add(416, TEXT("An Imp"));
    Packets.CreatureNameCache.Add(417, TEXT("Controlled creature"));
    Packets.PlayerNameCache.Add(10, TEXT("Pet"));

    const auto CreatePet = [&Entities]()
    {
        auto& Pet = Entities.PromoteToTyped(PetGuid, WowTypeMask::OBJECT | WowTypeMask::UNIT);
        Pet.Entry = 416;
        Pet.SetField(UnitField::MAXHEALTH, 100);
        return &Pet;
    };
    const auto RemovePet = [&Packets]()
    {
        Packets.HandlePacket(WowOpcode::SMSG_DESTROY_OBJECT, {uint8(PetGuid), 0, 0, 0, 0, 0, 0, 0, 0});
    };

    // FrameXML queries ownership during the pet bar callback. Server snapshots for
    // removal and the new bar can arrive in either order.
    Packets.OnPetBarUpdated.AddLambda([&Lua](const FWowPetActionBarState&)
    {
        Lua.ExecuteString(TEXT("barPetName = UnitName('pet'); barPetExists = UnitExists('pet')"));
    });
    const auto ClearPetBar = [&Packets]()
    {
        Packets.PetActionBar.PetGuid = PetGuid;
        Packets.HandlePacket(WowOpcode::SMSG_PET_SPELLS, {0, 0, 0, 0, 0, 0, 0, 0});
    };
    const TCHAR* MissingPet = TEXT("assert(not UnitExists('pet') and UnitGUID('PET') == nil and UnitName('pet') == nil)");
    const TCHAR* PetName = TEXT("assert(UnitExists('pet') and UnitName('pet') == 'An Imp')");

    TestTrue(TEXT("An owner field alone does not resolve a pet before it appears"), Lua.ExecuteString(MissingPet));
    auto* Pet = CreatePet();
    Pet->SetField(UnitField::HEALTH, 100);
    TestTrue(TEXT("The pet token resolves when its entity arrives"), Lua.ExecuteString(PetName));
    Pet->SetField(UnitField::HEALTH, 0);
    TestTrue(TEXT("Death leaves the unit and its name addressable"), Lua.ExecuteString(PetName));
    RemovePet();
    ClearPetBar();
    TestTrue(TEXT("The bar refresh after destruction sees no pet while SUMMON is still set"),
        Player.GetField64(UnitField::SUMMON) == PetGuid && Lua.ExecuteString(TEXT("assert(not barPetExists and barPetName == nil)")));

    CreatePet();
    TestTrue(TEXT("Recreating the same GUID restores the token without an owner update"), Lua.ExecuteString(PetName));
    ClearPetBar();
    TestTrue(TEXT("Clearing the bar first preserves an existing unit token"),
        Lua.ExecuteString(TEXT("assert(barPetExists and barPetName == 'An Imp')")));
    RemovePet();
    TestTrue(TEXT("The token is gone when the object removal follows the bar update"), Lua.ExecuteString(MissingPet));

    CreatePet();
    Player.SetField(UnitField::CHARM, uint32(CharmGuid));
    TestTrue(TEXT("A pending charm still takes precedence over the summon"), Lua.ExecuteString(MissingPet));
    Entities.PromoteToTyped(CharmGuid, WowTypeMask::OBJECT | WowTypeMask::UNIT).Entry = 417;
    TestTrue(TEXT("The current charm resolves when its entity arrives"),
        Lua.ExecuteString(TEXT("assert(UnitName('pet') == 'Controlled creature')")));
    Player.SetField(UnitField::CHARM, 0);
    TestTrue(TEXT("Removing charm restores the still-present summoned pet"), Lua.ExecuteString(PetName));
    return true;
}
#endif
