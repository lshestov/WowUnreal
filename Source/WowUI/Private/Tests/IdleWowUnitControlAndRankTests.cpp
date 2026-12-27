#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
#include "../LuaApi/LuaApiRegistry.h"
#include "Misc/ScopeExit.h"
#include "UObject/StrongObjectPtr.h"
#include "WowConnectionManager.h"
#include "WowLuaVM.h"

namespace
{
void SetGuidField(FWowEntity& Entity, uint16 Field, uint64 Guid)
{
    Entity.SetField(Field, uint32(Guid));
    Entity.SetField(Field + 1, uint32(Guid >> 32));
}

TArray<uint8> GroupList(uint8 Type, uint64 Leader, uint8 SelfFlags, uint8 PeerFlags)
{
    TArray<uint8> Packet{Type, 0, SelfFlags, 0};
    const auto Append = [&Packet](auto Value) {
        Packet.Append(reinterpret_cast<const uint8*>(&Value), sizeof(Value));
    };
    const auto Member = [&](const ANSICHAR* Name, uint64 Guid, uint8 Status, uint8 Flags) {
        Packet.Append(reinterpret_cast<const uint8*>(Name), FCStringAnsi::Strlen(Name) + 1);
        Append(Guid);
        Packet.Append({Status, 0, Flags, 0});
    };
    Append(uint64(42)); // Group GUID
    Append(uint32(1));  // Sequence
    Append(uint32(2));  // Members excluding the recipient
    Member("Peer", 2, 0, PeerFlags);
    Member("Member", 3, 1, 0x02); // Main tank assignment
    Append(Leader);
    Packet.Add(0);      // Loot method
    Append(uint64(0)); // Master looter
    Packet.Append({2, 0, 0, 0});
    return Packet;
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowUnitControlAndRankTest, "WowUnreal.Hud.UnitControlAndRank",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowUnitControlAndRankTest::RunTest(const FString&)
{
    TStrongObjectPtr<UWowConnectionManager> Connection{NewObject<UWowConnectionManager>()};
    FWowLuaContext Context;
    FWowLuaVM Lua;
    if (!TestTrue(TEXT("Initialize Lua"), Lua.Initialize(false))) return false;
    WowLuaApi::RegisterAll(Lua.GetState());
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT { WowLuaApi::ClearContext(Lua.GetState()); };

    TestTrue(TEXT("Missing session and tokens preserve legacy nil results and boolean aliases"),
        Lua.ExecuteString(TEXT(R"LUA(
            assert(UnitIsCharmed('player') == nil and select('#', UnitIsPossessed('pet')) == 1)
            assert(UnitIsRaidOfficer('player') == nil and IsRaidOfficer() == nil)
            assert(UnitIsPartyLeader('player') == nil and IsPartyLeader() == nil and IsRaidLeader() == nil)
            assert(UnitIsGroupLeader('player') == false and UnitIsGroupAssistant('player') == false)
        )LUA")));

    auto& Handler = Connection->PacketHandler;
    auto& Entities = Handler.EntityManager;
    Context.ConnectionManager = Connection.Get();
    Context.EntityManager = &Entities;
    constexpr uint64 PlayerGuid = 1;
    constexpr uint64 PetGuid = 0xF14000000000000AULL;
    constexpr uint64 CharmGuid = 0xF13000000000000BULL;
    Entities.LocalPlayerGuid = PlayerGuid;
    auto& Player = Entities.PromoteToTyped(PlayerGuid, WowTypeMask::UNIT | WowTypeMask::PLAYER);
    auto& Pet = Entities.PromoteToTyped(PetGuid, WowTypeMask::UNIT);
    auto& Charm = Entities.PromoteToTyped(CharmGuid, WowTypeMask::UNIT);
    SetGuidField(Player, UnitField::SUMMON, PetGuid);
    SetGuidField(Pet, UnitField::SUMMONEDBY, PlayerGuid);
    Pet.SetField(UnitField::FLAGS, 0x00000008);
    SetGuidField(Charm, UnitField::CREATEDBY, PetGuid);
    Charm.SetField(UnitField::FLAGS, 0x00002000); // Spell silence
    Context.FocusGuid = CharmGuid;
    TestTrue(TEXT("A summoned pet is player-controlled and a creature with a creator is independent"),
        Lua.ExecuteString(TEXT(R"LUA(
            assert(UnitPlayerControlled('pet') == 1)
            assert(UnitIsCharmed('pet') == nil and UnitIsPossessed('pet') == nil)
            assert(UnitPlayerControlled('focus') == nil)
            assert(UnitIsCharmed('focus') == nil and UnitIsPossessed('focus') == nil)
        )LUA")));

    SetGuidField(Player, UnitField::CHARMEDBY, uint64(0xF1300000) << 32);
    SetGuidField(Player, UnitField::CHARM, CharmGuid);
    SetGuidField(Charm, UnitField::CHARMEDBY, PlayerGuid);
    Charm.SetField(UnitField::FLAGS, 0x00000008);
    TestTrue(TEXT("Charm checks the complete charmer GUID and follows the owner's active pet token"),
        Lua.ExecuteString(TEXT(R"LUA(
            assert(UnitIsCharmed('player') == 1 and UnitIsCharmed('pet') == 1)
            assert(UnitIsCharmed() == nil and UnitIsCharmed(nil) == nil)
            assert(UnitPlayerControlled('pet') == 1 and UnitIsPossessed('pet') == nil)
        )LUA")));

    SetGuidField(Charm, UnitField::CHARMEDBY, 0);
    Charm.SetField(UnitField::FLAGS, 0x01000000);
    TestTrue(TEXT("Possession is the replicated flag and has its own result even without a charm GUID"),
        Lua.ExecuteString(TEXT(R"LUA(
            assert(UnitIsPossessed('pet') == 1 and UnitIsCharmed('pet') == nil)
            assert(UnitPlayerControlled('pet') == nil and UnitIsPossessed('missing') == nil)
        )LUA")));
    Entities.Remove(CharmGuid);
    TestTrue(TEXT("A despawned controlled unit disappears while owner CHARM still points to it"),
        Lua.ExecuteString(TEXT("assert(UnitIsPossessed('pet') == nil and UnitIsCharmed('pet') == nil)")));
    SetGuidField(Player, UnitField::CHARM, 0);
    SetGuidField(Player, UnitField::CHARMEDBY, 0);

    Handler.HandlePacket(WowOpcode::SMSG_GROUP_LIST, GroupList(2, PlayerGuid, 0, 0x01));
    auto* Offline = Handler.RemoteGroupMembers.Find(2);
    if (!TestNotNull(TEXT("Parsed the initial raid roster"), Offline)) return false;
    Offline->Player.SetField(UnitField::FLAGS, 0x01000000);
    SetGuidField(Offline->Player, UnitField::CHARMEDBY, PlayerGuid);
    TestTrue(TEXT("Initial raid rank enables the leader, recognizes an offline assistant and excludes main tank"),
        Lua.ExecuteString(TEXT(R"LUA(
            assert(IsRaidOfficer() == 1 and IsRaidLeader() == 1 and IsPartyLeader() == 1)
            assert(UnitIsPartyLeader('player') == 1 and UnitIsRaidOfficer('raid1') == 1)
            assert(UnitIsGroupLeader('player') == true and UnitIsGroupAssistant('player') == false)
            assert(UnitIsRaidOfficer('raid2') == 1 and UnitIsRaidOfficer('Peer') == 1)
            assert(UnitIsGroupAssistant('party1') == true and UnitIsGroupLeader('raid2') == false)
            assert(UnitIsRaidOfficer('raid3') == nil and UnitIsGroupAssistant('raid3') == false)
            assert(select(2, GetRaidRosterInfo(1)) == 2 and select(2, GetRaidRosterInfo(2)) == 1)
            assert(UnitIsRaidOfficer(nil) == nil and UnitIsGroupLeader(nil) == false)
            assert(UnitIsPartyLeader(nil) == nil and UnitIsRaidOfficer('pet') == nil)
            assert(UnitIsCharmed('raid2') == nil and UnitIsPossessed('raid2') == nil)
        )LUA")));

    Handler.HandlePacket(WowOpcode::SMSG_GROUP_LIST, GroupList(2, 2, 0x01, 0));
    TestTrue(TEXT("Roster updates apply to local assistant and offline leader without an entity update"),
        Lua.ExecuteString(TEXT(R"LUA(
            assert(IsRaidOfficer() == 1 and IsPartyLeader() == nil and IsRaidLeader() == nil)
            assert(UnitIsGroupAssistant('player') == true and UnitIsGroupLeader('player') == false)
            assert(UnitIsPartyLeader('raid2') == 1 and UnitIsRaidOfficer('raid2') == 1)
            assert(UnitIsGroupLeader('raid2') == true and UnitIsGroupAssistant('raid2') == false)
        )LUA")));

    Handler.HandlePacket(WowOpcode::SMSG_GROUP_LIST, GroupList(0, PlayerGuid, 0, 0));
    TestTrue(TEXT("Party leadership is separate from the raid-only officer and assistant checks"),
        Lua.ExecuteString(TEXT(R"LUA(
            assert(IsPartyLeader() == 1 and IsRaidLeader() == 1 and UnitIsPartyLeader('player') == 1)
            assert(IsRaidOfficer() == nil and UnitIsRaidOfficer('player') == nil)
            assert(UnitIsGroupAssistant('party1') == false and UnitIsRaidOfficer('raid2') == nil)
        )LUA")));

    Handler.HandlePacket(WowOpcode::SMSG_GROUP_UNINVITE, {});
    auto& OutsideLeader = Entities.PromoteToTyped(4, WowTypeMask::UNIT | WowTypeMask::PLAYER);
    OutsideLeader.SetField(PlayerField::FLAGS, 0x00000001);
    Context.WorldMouseoverGuid = OutsideLeader.Guid;
    TestTrue(TEXT("Leaving clears roster ranks and a visible outside leader retains the stock player flag"),
        Lua.ExecuteString(TEXT(R"LUA(
            assert(IsPartyLeader() == nil and IsRaidOfficer() == nil and UnitIsRaidOfficer('raid1') == nil)
            assert(UnitIsPartyLeader('mouseover') == 1 and UnitIsGroupLeader('mouseover') == false)
            assert(UnitIsRaidOfficer('mouseover') == nil and UnitIsGroupAssistant('mouseover') == false)
        )LUA")));
    return true;
}
#endif
