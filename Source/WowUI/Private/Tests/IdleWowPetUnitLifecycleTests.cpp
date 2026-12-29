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
        Lua.ExecuteString(TEXT("barPetName = UnitName('pet'); barPetExists = UnitExists('pet'); barPetSheet = HasPetUI()"));
    });
    const auto ClearPetBar = [&Packets]()
    {
        Packets.PetActionBar.PetGuid = PetGuid;
        Packets.HandlePacket(WowOpcode::SMSG_PET_SPELLS, {0, 0, 0, 0, 0, 0, 0, 0});
    };
    const TCHAR* MissingPet = TEXT("assert(not UnitExists('pet') and UnitGUID('PET') == nil and UnitName('pet') == nil and not HasPetUI())");
    const TCHAR* PetName = TEXT("assert(UnitExists('pet') and UnitName('pet') == 'An Imp')");

    TestTrue(TEXT("An owner field alone does not resolve a pet before it appears"), Lua.ExecuteString(MissingPet));
    auto* Pet = CreatePet();
    Pet->SetField(UnitField::HEALTH, 100);
    TestTrue(TEXT("The pet token resolves when its entity arrives"), Lua.ExecuteString(PetName));
    TestTrue(TEXT("A summon with no PETNUMBER has a unit token but no pet sheet"),
        Lua.ExecuteString(TEXT("local sheet, xp = HasPetUI(); assert(UnitExists('pet') and not sheet and not xp)")));
    Pet->SetField(UnitField::PETNUMBER, 5);
    Pet->SetField(UnitField::CREATEDBY, uint32(PlayerGuid));
    Player.SetField(UnitField::BYTES_0, 9u << 8);
    TestTrue(TEXT("A demon with a pet number has a pet sheet without hunter experience"),
        Lua.ExecuteString(TEXT("local sheet, xp = HasPetUI(); assert(sheet and not xp)")));
    Player.SetField(UnitField::BYTES_0, 3u << 8);
    TestTrue(TEXT("The same pet number with a hunter creator enables experience"),
        Lua.ExecuteString(TEXT("local sheet, xp = HasPetUI(); assert(sheet and xp)")));
    Pet->SetField(UnitField::HEALTH, 0);
    TestTrue(TEXT("Death leaves the unit and its name addressable"), Lua.ExecuteString(PetName));
    RemovePet();
    ClearPetBar();
    TestTrue(TEXT("The bar refresh after destruction sees no pet while SUMMON is still set"),
        Player.GetField64(UnitField::SUMMON) == PetGuid && Lua.ExecuteString(TEXT("assert(not barPetExists and barPetName == nil and not barPetSheet)")));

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

    TArray<TArray<uint8>> RefreshRequests;
    Packets.OnSendPacket.BindLambda([&](uint32 Opcode, const TArray<uint8>& Body)
    {
        if (Opcode == WowOpcode::CMSG_REQUEST_PET_INFO) RefreshRequests.Add(Body);
    });
    const auto PublishCharm = [&Packets](uint8 Guid)
    {
        static_assert(UnitField::CHARM + 1 < 32);
        constexpr uint32 Mask = 3u << UnitField::CHARM;
        Packets.HandlePacket(WowOpcode::SMSG_UPDATE_OBJECT, {1, 0, 0, 0, 0, 1, uint8(PlayerGuid), 1,
            uint8(Mask), uint8(Mask >> 8), uint8(Mask >> 16), uint8(Mask >> 24), Guid, 0, 0, 0, 0, 0, 0, 0});
    };

    Packets.PetActionBar.PetGuid = CharmGuid;
    PublishCharm(11);
    TestEqual(TEXT("Switching directly between two charms does not query the underlying pet"), RefreshRequests.Num(), 0);
    Packets.HandlePacket(WowOpcode::SMSG_PET_SPELLS, {0, 0, 0, 0, 0, 0, 0, 0});
    PublishCharm(0);
    TestTrue(TEXT("Removing charm restores the still-present summoned pet"), Lua.ExecuteString(PetName));
    if (TestEqual(TEXT("Releasing the charm requests the surviving pet's spells once"), RefreshRequests.Num(), 1))
        TestTrue(TEXT("The pet information request has no payload"), RefreshRequests[0].IsEmpty());

    PublishCharm(0);
    PublishCharm(CharmGuid);
    Packets.PetActionBar.PetGuid = PetGuid;
    PublishCharm(0);
    TestEqual(TEXT("An already restored pet bar needs no request"), RefreshRequests.Num(), 1);

    PublishCharm(CharmGuid);
    Player.SetField(UnitField::SUMMON, 0);
    Packets.PetActionBar.Clear();
    PublishCharm(0);
    TestEqual(TEXT("Releasing a charm with no surviving pet needs no request"), RefreshRequests.Num(), 1);
    return true;
}
#endif
